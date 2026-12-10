#include "ahci.h"
#include "log.h"
#include "vmm.h"
#include "pmm.h"
#include "heap.h"
#include "kstring.h"
#include "devfs.h"
#include "vfs.h"
#include "ide.h"

#define HBA_PxCMD_ST    0x0001
#define HBA_PxCMD_FRE   0x0010
#define HBA_PxCMD_FR    0x4000
#define HBA_PxCMD_CR    0x8000

#define ATA_CMD_READ_DMA_EX     0x25
#define ATA_CMD_WRITE_DMA_EX    0x35
#define ATA_CMD_IDENTIFY        0xEC

#define AHCI_BOUNCE_PAGES       16
#define AHCI_BOUNCE_BYTES       (AHCI_BOUNCE_PAGES * PAGE_SIZE) // 64 KB
#define AHCI_BOUNCE_SECTORS     (AHCI_BOUNCE_BYTES / 512)       // 128 sectors

static hba_mem_t *g_hba = NULL;
static int g_primary_port = -1;
static hba_cmd_header_t *g_cmd_headers[32];
static hba_cmd_tbl_t *g_cmd_tbls[32];
static void *g_bounce_phys = NULL;
static uint8_t *g_bounce_virt = NULL;
static uint64_t g_capacity_sectors = 0;

static int check_type(hba_port_t *port) {
    uint32_t ssts = port->ssts;
    uint8_t ipm = (ssts >> 8) & 0x0F;
    uint8_t det = ssts & 0x0F;

    if (det != HBA_PORT_DET_PRESENT) return 0;
    if (ipm != HBA_PORT_IPM_ACTIVE) return 0;

    switch (port->sig) {
        case SATA_SIG_ATAPI: return 2;
        case SATA_SIG_SEMB:  return 3;
        case SATA_SIG_PM:    return 4;
        default:             return 1;
    }
}

static void port_stop_cmd(hba_port_t *port) {
    port->cmd &= ~HBA_PxCMD_ST;
    port->cmd &= ~HBA_PxCMD_FRE;

    for (int timeout = 0; timeout < 10000; timeout++) {
        if (!(port->cmd & (HBA_PxCMD_FR | HBA_PxCMD_CR))) break;
        __asm__ volatile("pause");
    }
}

static void port_start_cmd(hba_port_t *port) {
    while (port->cmd & HBA_PxCMD_CR) { __asm__ volatile("pause"); }
    port->cmd |= HBA_PxCMD_FRE;
    port->cmd |= HBA_PxCMD_ST;
}

static void port_configure(hba_port_t *port, int port_no) {
    port_stop_cmd(port);

    void *clb_phys = pmm_alloc_page();
    void *clb_virt = vmm_phys_to_virt(clb_phys);
    memset(clb_virt, 0, PAGE_SIZE);

    port->clb = (uint32_t)(uint64_t)clb_phys;
    port->clbu = (uint32_t)((uint64_t)clb_phys >> 32);
    g_cmd_headers[port_no] = (hba_cmd_header_t *)clb_virt;

    void *fb_phys = pmm_alloc_page();
    void *fb_virt = vmm_phys_to_virt(fb_phys);
    memset(fb_virt, 0, PAGE_SIZE);

    port->fb = (uint32_t)(uint64_t)fb_phys;
    port->fbu = (uint32_t)((uint64_t)fb_phys >> 32);

    void *ctbl_phys = pmm_alloc_page();
    void *ctbl_virt = vmm_phys_to_virt(ctbl_phys);
    memset(ctbl_virt, 0, PAGE_SIZE);
    g_cmd_tbls[port_no] = (hba_cmd_tbl_t *)ctbl_virt;

    hba_cmd_header_t *cmd_hdr = &g_cmd_headers[port_no][0];
    cmd_hdr->ctba = (uint32_t)(uint64_t)ctbl_phys;
    cmd_hdr->ctbau = (uint32_t)((uint64_t)ctbl_phys >> 32);

    port->serr = (uint32_t)-1;
    port->is = (uint32_t)-1;

    port_start_cmd(port);
}

static int ahci_exec_dma(uint8_t port_no, uint8_t cmd, uint64_t lba, uint32_t count, int is_write) {
    if (!g_hba || port_no >= 32 || !g_bounce_phys || count == 0 || count > AHCI_BOUNCE_SECTORS) return -1;
    hba_port_t *port = &g_hba->ports[port_no];

    for (uint32_t wait = 0; wait < 1000000; wait++) {
        if (!(port->tfd & 0x88)) break;
        __asm__ volatile("pause");
    }

    port->is = (uint32_t)-1;
    int slot = 0;

    hba_cmd_header_t *cmd_hdr = &g_cmd_headers[port_no][slot];
    cmd_hdr->cfl = sizeof(uint32_t) * 5;
    cmd_hdr->w = is_write ? 1 : 0;
    cmd_hdr->prdtl = 1;

    hba_cmd_tbl_t *cmd_tbl = g_cmd_tbls[port_no];
    memset(cmd_tbl, 0, sizeof(hba_cmd_tbl_t));

    cmd_tbl->prdt_entry[0].dba = (uint32_t)(uint64_t)g_bounce_phys;
    cmd_tbl->prdt_entry[0].dbau = (uint32_t)((uint64_t)g_bounce_phys >> 32);
    cmd_tbl->prdt_entry[0].dbc = (count * 512) - 1;
    cmd_tbl->prdt_entry[0].i = 1;

    uint8_t *fis = cmd_tbl->cfis;
    fis[0] = FIS_TYPE_REG_H2D;
    fis[1] = 0x80;
    fis[2] = cmd;

    fis[4] = (uint8_t)lba;
    fis[5] = (uint8_t)(lba >> 8);
    fis[6] = (uint8_t)(lba >> 16);
    fis[7] = (cmd == ATA_CMD_IDENTIFY) ? 0x00 : 0x40;

    fis[8] = (uint8_t)(lba >> 24);
    fis[9] = (uint8_t)(lba >> 32);
    fis[10] = (uint8_t)(lba >> 40);

    fis[12] = (uint8_t)count;
    fis[13] = (uint8_t)(count >> 8);

    port->ci = 1U << slot;

    uint32_t timeout = 0;
    while (port->ci & (1U << slot)) {
        if (++timeout > 1000000) {
            klog(LOG_ERROR, "AHCI: Command 0x%x timeout on port %d LBA %llu", cmd, port_no, lba);
            return -1;
        }
        __asm__ volatile("pause");
    }

    if (port->is & (1U << 30)) {
        klog(LOG_ERROR, "AHCI: Disk error on port %d (cmd 0x%x)", port_no, cmd);
        return -1;
    }
    return 0;
}

int ahci_read_sectors(uint8_t port_no, uint64_t lba, uint32_t count, void *buf) {
    if (!buf || count == 0) return count == 0 ? 0 : -1;
    uint32_t done = 0;
    uint8_t *dst = (uint8_t *)buf;
    while (done < count) {
        uint32_t batch = count - done;
        if (batch > AHCI_BOUNCE_SECTORS) batch = AHCI_BOUNCE_SECTORS;
        if (ahci_exec_dma(port_no, ATA_CMD_READ_DMA_EX, lba + done, batch, 0) != 0) return -1;
        memcpy(dst + (size_t)done * 512, g_bounce_virt, (size_t)batch * 512);
        done += batch;
    }
    return 0;
}

int ahci_write_sectors(uint8_t port_no, uint64_t lba, uint32_t count, const void *buf) {
    if (!buf || count == 0) return count == 0 ? 0 : -1;
    uint32_t done = 0;
    const uint8_t *src = (const uint8_t *)buf;
    while (done < count) {
        uint32_t batch = count - done;
        if (batch > AHCI_BOUNCE_SECTORS) batch = AHCI_BOUNCE_SECTORS;
        memcpy(g_bounce_virt, src + (size_t)done * 512, (size_t)batch * 512);
        if (ahci_exec_dma(port_no, ATA_CMD_WRITE_DMA_EX, lba + done, batch, 1) != 0) return -1;
        done += batch;
    }
    return 0;
}

static uint32_t ahci_vfs_rw(uint64_t offset, uint32_t size, uint8_t *buffer, bool is_write) {
    if (g_primary_port < 0 || !buffer) return (uint32_t)-1;
    if (size == 0) return 0;

    uint32_t transferred = 0;
    uint8_t sec_tmp[512];

    while (transferred < size) {
        uint64_t cur_off = offset + transferred;
        uint64_t cur_lba = cur_off / 512;
        uint32_t in_sec = (uint32_t)(cur_off % 512);
        uint32_t rem = size - transferred;

        if (in_sec == 0 && rem >= 512) {
            uint32_t secs = rem / 512;
            if (secs > AHCI_BOUNCE_SECTORS) secs = AHCI_BOUNCE_SECTORS;
            int rc = is_write
                ? ahci_write_sectors((uint8_t)g_primary_port, cur_lba, secs, buffer + transferred)
                : ahci_read_sectors((uint8_t)g_primary_port, cur_lba, secs, buffer + transferred);
            if (rc != 0) return transferred > 0 ? transferred : (uint32_t)-1;
            transferred += secs * 512;
        } else {
            uint32_t chunk = 512 - in_sec;
            if (chunk > rem) chunk = rem;
            if (is_write) {
                if (in_sec != 0 || chunk < 512) {
                    if (ahci_read_sectors((uint8_t)g_primary_port, cur_lba, 1, sec_tmp) != 0) {
                        return transferred > 0 ? transferred : (uint32_t)-1;
                    }
                }
                memcpy(sec_tmp + in_sec, buffer + transferred, chunk);
                if (ahci_write_sectors((uint8_t)g_primary_port, cur_lba, 1, sec_tmp) != 0) {
                    return transferred > 0 ? transferred : (uint32_t)-1;
                }
            } else {
                if (ahci_read_sectors((uint8_t)g_primary_port, cur_lba, 1, sec_tmp) != 0) {
                    return transferred > 0 ? transferred : (uint32_t)-1;
                }
                memcpy(buffer + transferred, sec_tmp + in_sec, chunk);
            }
            transferred += chunk;
        }
    }
    return transferred;
}

static uint32_t ahci_vfs_read(vfs_node_t *node, uint64_t offset, uint32_t size, uint8_t *buffer) {
    (void)node;
    return ahci_vfs_rw(offset, size, buffer, false);
}

static uint32_t ahci_vfs_write(vfs_node_t *node, uint64_t offset, uint32_t size, uint8_t *buffer) {
    (void)node;
    return ahci_vfs_rw(offset, size, buffer, true);
}

static int ahci_ioctl(vfs_node_t *node, int request, void *arg) {
    (void)node;
    if (g_primary_port < 0 || !arg) return -1;

    if (request == IDE_IOCTL_GET_DISK_INFO) {
        ide_disk_info_t *info = (ide_disk_info_t *)arg;
        info->total_sectors = g_capacity_sectors;
        info->bytes_per_sector = 512;
        return 0;
    } else if (request == IDE_IOCTL_READ_BLOCKS) {
        ide_read_blocks_t *rb = (ide_read_blocks_t *)arg;
        return ahci_read_sectors((uint8_t)g_primary_port, rb->lba, rb->count, rb->buffer);
    } else if (request == IDE_IOCTL_WRITE_BLOCKS) {
        ide_write_blocks_t *wb = (ide_write_blocks_t *)arg;
        return ahci_write_sectors((uint8_t)g_primary_port, wb->lba, wb->count, wb->buffer);
    }
    return -1;
}

void ahci_init(pci_device_t *dev) {
    klog(LOG_INFO, "AHCI: Initializing SATA controller via PCI DMA...");

    uint64_t abar_phys = dev->bars[5].base;
    if (!abar_phys) {
        klog(LOG_ERROR, "AHCI: Missing BAR5 ABAR.");
        return;
    }

    if (!g_bounce_phys) {
        g_bounce_phys = pmm_alloc_pages(AHCI_BOUNCE_PAGES);
        if (!g_bounce_phys) {
            klog(LOG_ERROR, "AHCI: Failed to allocate DMA bounce buffer.");
            return;
        }
        g_bounce_virt = (uint8_t *)vmm_phys_to_virt(g_bounce_phys);
        memset(g_bounce_virt, 0, AHCI_BOUNCE_BYTES);
    }

    g_hba = (hba_mem_t *)vmm_phys_to_virt((void *)abar_phys);
    g_hba->ghc |= (1U << 31); // Enable AHCI

    uint32_t pi = g_hba->pi;
    for (int i = 0; i < 32; i++) {
        if (pi & (1U << i)) {
            int type = check_type(&g_hba->ports[i]);
            if (type == 1) { // SATA drive
                klog(LOG_INFO, "AHCI: SATA drive discovered on port %d", i);
                port_configure(&g_hba->ports[i], i);
                if (g_primary_port < 0) g_primary_port = i;
            }
        }
    }

    if (g_primary_port >= 0) {
        if (ahci_exec_dma((uint8_t)g_primary_port, ATA_CMD_IDENTIFY, 0, 1, 0) == 0) {
            const uint16_t *id = (const uint16_t *)g_bounce_virt;
            if (id[83] & (1U << 10)) {
                g_capacity_sectors = (uint64_t)id[100] |
                                     ((uint64_t)id[101] << 16) |
                                     ((uint64_t)id[102] << 32) |
                                     ((uint64_t)id[103] << 48);
            }
            if (g_capacity_sectors == 0) {
                g_capacity_sectors = (uint64_t)id[60] | ((uint64_t)id[61] << 16);
            }
        }
        if (g_capacity_sectors == 0) g_capacity_sectors = (256ULL * 1024ULL * 1024ULL) / 512ULL;

        vfs_node_t *sda = (vfs_node_t *)kmalloc(sizeof(vfs_node_t));
        if (sda) {
            memset(sda, 0, sizeof(vfs_node_t));
            strncpy(sda->name, "sda", sizeof(sda->name) - 1);
            sda->flags = VFS_BLOCKDEVICE | VFS_CHARDEVICE;
            sda->inode = vfs_get_next_inode();
            sda->read = ahci_vfs_read;
            sda->write = ahci_vfs_write;
            sda->ioctl = ahci_ioctl;
            sda->length = 0xFFFFFFFFU;
            sda->mode = 0660;
            devfs_register_device("sda", sda);
            klog(LOG_INFO, "AHCI: Registered /dev/sda (%u MB)",
                 (uint32_t)((g_capacity_sectors * 512ULL) / (1024ULL * 1024ULL)));
        }
    }
}
