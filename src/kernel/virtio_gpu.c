/* Modern VirtIO PCI GPU control queue. Virgl capset 1 command layouts follow
 * virglrenderer src/virgl_protocol.h. All wire values are little-endian on x86. */
#include "virtio.h"
#include "virtio_gpu.h"
#include "kstring.h"
#include "log.h"
#include "pmm.h"
#include "vmm.h"

enum { COMMON = 1, NOTIFY = 2, DEVICE = 4, QSIZE = 8, EDGE = 64 };
enum { UNREF = 0x102, ATTACH_BACKING = 0x106, GET_CAPSET_INFO = 0x108, GET_CAPSET,
       CTX_CREATE = 0x200, CTX_DESTROY, CTX_ATTACH, CTX_DETACH, CREATE_3D,
       TO_HOST_3D, FROM_HOST_3D, SUBMIT_3D, OK = 0x1100, CAP_INFO = 0x1102, CAP_DATA };
enum { FEATURE_SEL = 0, FEATURES = 4, DRIVER_SEL = 8, DRIVER_FEATURES = 12,
       STATUS = 20, QUEUE_SELECT = 22, QUEUE_SIZE = 24, QUEUE_ENABLE = 28,
       NOTIFY_OFFSET = 30, DESC_ADDR = 32, AVAIL_ADDR = 40, USED_ADDR = 48 };

struct cap { uint64_t base; uint32_t size, multiplier; };
struct header { uint32_t type, flags; uint64_t fence; uint32_t context, reserved; };
struct message { struct header hdr; uint32_t data[(PAGE_SIZE - 24) / 4]; };
_Static_assert(sizeof(struct message) == PAGE_SIZE, "virtio-gpu control header size");

static struct {
    volatile uint8_t *common;
    volatile uint16_t *notify;
    vring_desc_t *desc;
    vring_avail_t *avail;
    volatile vring_used_t *used;
    struct message *request, *reply;
    uint64_t phys, fence;
    uint16_t consumed;
    bool broken;
} gpu;

static uint8_t cfg8(const pci_device_t *p, unsigned off) {
    return pci_config_read_byte(p->bus, p->device, p->func, off);
}
static uint32_t cfg32(const pci_device_t *p, unsigned off) {
    return pci_config_read_dword(p->bus, p->device, p->func, off);
}
static bool capabilities(const pci_device_t *p, struct cap caps[5]) {
    if (!(pci_config_read_word(p->bus, p->device, p->func, PCI_STATUS) & 16)) return false;
    unsigned off = cfg8(p, PCI_CAPABILITY_LIST);
    for (unsigned i = 0; i < 48 && off >= 0x40 && off <= 0xfc && !(off & 3); i++) {
        unsigned next = cfg8(p, off + 1);
        unsigned len = cfg8(p, off + 2), type = cfg8(p, off + 3);
        if (cfg8(p, off) == 9 && off + len <= 256 && len >= 16 &&
            (type == COMMON || type == DEVICE || (type == NOTIFY && len >= 20))) {
            unsigned bar = cfg8(p, off + 4);
            uint64_t offset = cfg32(p, off + 8), size = cfg32(p, off + 12);
            if (bar < 6 && !caps[type].size && !p->bars[bar].type && p->bars[bar].base &&
                offset <= p->bars[bar].size && size <= p->bars[bar].size - offset) {
                caps[type] = (struct cap){p->bars[bar].base + offset, size,
                                         type == NOTIFY ? cfg32(p, off + 16) : 0};
            }
        }
        off = next;
    }
    return caps[COMMON].size >= 56 && caps[NOTIFY].size >= 2 && caps[DEVICE].size >= 16;
}

/* Each register window has two pages reserved so an unaligned register block
 * can cross a physical page. Refuse an occupied PML4 slot on installation. */
#define GPU_MMIO_BASE 0xfffffb8000000000ull
static volatile void *map_cap(struct cap cap, uint64_t offset, unsigned size, unsigned slot) {
    if (offset > cap.size || size > cap.size - offset) return NULL;
    uint64_t p = cap.base + offset, disp = p & (PAGE_SIZE - 1);
    uintptr_t va = GPU_MMIO_BASE + 2 * slot * PAGE_SIZE;
    for (unsigned i = 0; i < disp + size; i += PAGE_SIZE)
        vmm_map_page(kernel_pml4, (void *)(va + i), (void *)(p - disp + i),
                     PAGE_PRESENT | PAGE_WRITE | (1u << 3) | (1u << 4) |
                     (vmm_nx_supported ? PAGE_NO_EXEC : 0));
    return (volatile void *)(va + disp);
}

#define REG(type, off) (*(volatile type *)(gpu.common + (off)))
static void queue_addr(unsigned reg, uint64_t addr) {
    REG(uint32_t, reg) = addr;
    REG(uint32_t, reg + 4) = addr >> 32;
}

static bool start_queue(const pci_device_t *p, struct cap caps[5]) {
    if (kernel_pml4->entries[(GPU_MMIO_BASE >> 39) & 511] & PAGE_PRESENT) return false;
    uint16_t cmd = pci_config_read_word(p->bus, p->device, p->func, PCI_COMMAND);
    pci_config_write_word(p->bus, p->device, p->func, PCI_COMMAND, cmd | 6);
    gpu.common = map_cap(caps[COMMON], 0, 56, COMMON);
    REG(uint8_t, STATUS) = 0;
    for (unsigned i = 0; REG(uint8_t, STATUS); i++) {
        if (i == 1000000) return false;
        __asm__ volatile ("pause");
    }
    REG(uint8_t, STATUS) = 1;
    REG(uint8_t, STATUS) = 3;
    /* VIRGL (bit 0) and VERSION_1 (bit 32), split ring without interrupts. */
    for (unsigned bank = 0; bank < 2; bank++) {
        REG(uint32_t, FEATURE_SEL) = bank;
        if (!(REG(uint32_t, FEATURES) & 1)) return false;
        REG(uint32_t, DRIVER_SEL) = bank;
        REG(uint32_t, DRIVER_FEATURES) = 1;
    }
    REG(uint8_t, STATUS) = 11;
    if (!(REG(uint8_t, STATUS) & 8)) return false;
    REG(uint16_t, QUEUE_SELECT) = 0;
    if (REG(uint16_t, QUEUE_SIZE) < QSIZE || REG(uint16_t, QUEUE_ENABLE)) return false;
    uint64_t off = (uint64_t)REG(uint16_t, NOTIFY_OFFSET) * caps[NOTIFY].multiplier;
    gpu.notify = map_cap(caps[NOTIFY], off, 2, NOTIFY);
    if (!gpu.notify) return false;
    gpu.phys = (uintptr_t)pmm_alloc_pages(3);
    if (!gpu.phys) return false;
    uint8_t *base = vmm_phys_to_virt((void *)gpu.phys);
    memset(base, 0, 3 * PAGE_SIZE);
    gpu.desc = (void *)base;
    gpu.avail = (void *)(base + 256);
    gpu.used = (void *)(base + 512);
    gpu.avail->flags = 1;
    gpu.request = (void *)(base + PAGE_SIZE);
    gpu.reply = (void *)(base + 2 * PAGE_SIZE);
    REG(uint16_t, QUEUE_SIZE) = QSIZE;
    queue_addr(DESC_ADDR, gpu.phys);
    queue_addr(AVAIL_ADDR, gpu.phys + 256);
    queue_addr(USED_ADDR, gpu.phys + 512);
    REG(uint16_t, QUEUE_ENABLE) = 1;
    REG(uint8_t, STATUS) = 15;
    return true;
}

/* One outstanding command. A fence orders 3D execution and the subsequent
 * readback. A timed-out DMA buffer stays pinned until a device reset. */
static bool command(uint32_t type, uint32_t ctx, const void *payload, unsigned bytes,
                    uint32_t expected, unsigned response_bytes) {
    if (gpu.broken || bytes > sizeof(gpu.request->data) || response_bytes > PAGE_SIZE) return false;
    uint64_t fence = ++gpu.fence;
    gpu.request->hdr = (struct header){type, 1, fence, ctx, 0};
    if (bytes && payload != gpu.request->data) memcpy(gpu.request->data, payload, bytes);
    memset(gpu.reply, 0, response_bytes);
    gpu.desc[0] = (vring_desc_t){gpu.phys + PAGE_SIZE, sizeof(struct header) + bytes,
                                 VRING_DESC_F_NEXT, 1};
    gpu.desc[1] = (vring_desc_t){gpu.phys + 2 * PAGE_SIZE, response_bytes, VRING_DESC_F_WRITE, 0};
    uint16_t seq = gpu.consumed;
    gpu.avail->ring[seq % QSIZE] = 0;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    gpu.avail->idx = (uint16_t)(seq + 1);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    *gpu.notify = 0;
    unsigned i = 0;
    while (gpu.used->idx == seq && ++i < 30000000) __asm__ volatile ("pause");
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    vring_used_elem_t completed = gpu.used->ring[seq % QSIZE];
    if (gpu.used->idx != (uint16_t)(seq + 1) || completed.id || completed.len < sizeof(struct header) ||
        completed.len > response_bytes) {
        gpu.broken = true;
        klog(LOG_ERROR, "virtio-gpu: queue failure opcode=%x, used=%u", type, gpu.used->idx);
        return false;
    }
    gpu.consumed++;
    if (gpu.reply->hdr.type != expected || completed.len != response_bytes ||
        !(gpu.reply->hdr.flags & 1) || gpu.reply->hdr.fence != fence) {
        klog(LOG_ERROR, "virtio-gpu: opcode=%x response=%x bytes=%u", type, gpu.reply->hdr.type, completed.len);
        return false;
    }
    return true;
}
static bool submit(uint32_t type, uint32_t ctx, const void *data, unsigned bytes) {
    return command(type, ctx, data, bytes, OK, sizeof(struct header));
}

static bool query_virgl(unsigned count) {
    for (unsigned index = 0; index < count && index < 64; index++) {
        uint32_t args[2] = {index, 0};
        if (!command(GET_CAPSET_INFO, 0, args, sizeof(args), CAP_INFO, sizeof(struct header) + 16))
            return false;
        if (gpu.reply->data[0] != 1) continue;
        unsigned version = gpu.reply->data[1], bytes = gpu.reply->data[2];
        if (!version || bytes < 72 || bytes > sizeof(gpu.reply->data)) return false;
        args[0] = 1;
        args[1] = 1;
        if (!command(GET_CAPSET, 0, args, sizeof(args), CAP_DATA, sizeof(struct header) + bytes))
            return false;
        /* v1 starts with version and a 512-bit sampler format mask. */
        if (!(gpu.reply->data[17] & (1u << 1))) return false;
        klog(LOG_INFO, "virtio-gpu: virgl capset=1 version=1 bytes=%u queue=%u", bytes, QSIZE);
        return true;
    }
    return false;
}

static bool ready;
bool virgl_available(void) { return ready && !gpu.broken; }

bool virgl_context(bool create) {
    uint32_t name[18] = {4, 0, 0x6f72794b}; /* Kyro */
    return create ? submit(CTX_CREATE, 1, name, sizeof(name)) : submit(CTX_DESTROY, 1, NULL, 0);
}

bool virgl_create_resource(unsigned id, unsigned target, unsigned format, unsigned bind,
                           unsigned width, unsigned height, uint64_t phys, unsigned size) {
    uint32_t desc[12] = {id, target, format, bind, width, height, 1, 1};
    uint32_t res[2] = {id, 0};
    struct { uint32_t id, n; uint64_t addr; uint32_t size, pad; } backing = {id, 1, phys, size, 0};
    if (!submit(CREATE_3D, 0, desc, sizeof(desc))) return false;
    if (submit(CTX_ATTACH, 1, res, sizeof(res)) &&
        (!phys || submit(ATTACH_BACKING, 0, &backing, sizeof(backing)))) return true;
    if (!submit(UNREF, 0, res, sizeof(res))) gpu.broken = true;
    return false;
}

bool virgl_release_resource(unsigned id) {
    uint32_t res[2] = {id, 0};
    return submit(UNREF, 0, res, sizeof(res));
}

bool virgl_transfer(unsigned id, bool upload, unsigned width, unsigned height) {
    uint32_t transfer[12] = {0, 0, 0, width, height, 1, 0, 0, id, 0, 0, 0};
    return submit(upload ? TO_HOST_3D : FROM_HOST_3D, 1, transfer, sizeof(transfer));
}

bool virgl_commands(const uint32_t *words, unsigned count) {
    if (count > sizeof(gpu.request->data) / 4 - 2 || gpu.broken) return false;
    uint32_t *data = gpu.request->data;
    data[0] = count * 4;
    data[1] = 0;
    memcpy(data + 2, words, count * 4);
    return submit(SUBMIT_3D, 1, data, (count + 2) * 4);
}

void virtio_gpu_init(pci_device_t *dev) {
    struct cap caps[5] = {0};
    if (gpu.common || !capabilities(dev, caps)) return;
    if (start_queue(dev, caps)) {
        volatile uint32_t *count = map_cap(caps[DEVICE], 12, 4, DEVICE);
        if (count && query_virgl(*count)) {
            ready = true;
            if (virgl_frame_selftest()) return;
            ready = false;
        }
    }
    if (gpu.common) REG(uint8_t, STATUS) |= VIRTIO_STATUS_FAILED;
    klog(LOG_WARN, "virtio-gpu: native virgl initialization incomplete");
}
