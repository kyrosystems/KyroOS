// VirtIO 1.2 sections 2.7 and 5.4. Transitional PCI interface, split queue 0.
// Called lazily after PCI enumeration. One device-owned buffer at a time.
#include "virtio_rng.h"
#include "virtio.h"
#include "port_io.h"
#include "pmm.h"
#include "vmm.h"
#include "kstring.h"
#include "log.h"
#include "errno.h"
#include "spinlock.h"

static struct {
    uint16_t port, size, consumed;
    vring_desc_t *desc;
    vring_avail_t *avail;
    volatile vring_used_t *used;
    uint8_t *data;
} q;
static spinlock_t busy;

static int disable(void) {
    // The device may still own the descriptor. Keep the DMA pages reserved
    // for the lifetime of the kernel, even after a timeout.
    outb(q.port + VIRTIO_REG_DEVICE_STATUS, VIRTIO_STATUS_FAILED);
    q.port = 0;
    klog(LOG_ERROR, "RNG: VirtIO-RNG disabled after device failure");
    return -EIO;
}

int virtio_rng_init(void) {
    if (q.port) return 0;
    for (pci_device_node_t *node = pci_devices; node; node = node->next) {
        pci_device_t *p = &node->device;
        if (p->vendor_id != 0x1af4 || p->device_id != 0x1005 ||
            !p->bars[0].type || !p->bars[0].base || p->bars[0].size < 20 ||
            p->bars[0].base > 0xffff - VIRTIO_REG_ISR_STATUS) continue;
        q.port = (uint16_t)p->bars[0].base;
        uint16_t pci_cmd = pci_config_read_word(p->bus,p->device,p->func,PCI_COMMAND);
        pci_config_write_word(p->bus,p->device,p->func,PCI_COMMAND,pci_cmd | 5);
        outb(q.port + VIRTIO_REG_DEVICE_STATUS, 0);
        if (inb(q.port + VIRTIO_REG_DEVICE_STATUS) != 0) return disable();
        uint8_t status = VIRTIO_STATUS_ACKNOWLEDGE;
        outb(q.port + VIRTIO_REG_DEVICE_STATUS, status);
        status |= VIRTIO_STATUS_DRIVER;
        outb(q.port + VIRTIO_REG_DEVICE_STATUS, status);
        outl(q.port + VIRTIO_REG_GUEST_FEATURES, 0);
        outw(q.port + VIRTIO_REG_QUEUE_SELECT, 0);
        unsigned n = inw(q.port + VIRTIO_REG_QUEUE_SIZE);
        if (!n || (n & (n-1)) || n > 32768) return disable();
        size_t avail = n * sizeof(vring_desc_t);
        size_t used = ALIGN_UP(avail + sizeof(vring_avail_t) + 2*(n+1), PAGE_SIZE);
        size_t data = ALIGN_UP(used + sizeof(vring_used_t) + n*sizeof(vring_used_elem_t) + 2, PAGE_SIZE);
        size_t pages = data/PAGE_SIZE + 1;
        void *phys = pmm_alloc_pages(pages);
        if (!phys) return disable();
        if ((uintptr_t)phys >> 12 > UINT32_MAX) {
            for (size_t i = 0; i < pages; i++) pmm_free_page((uint8_t *)phys + i*PAGE_SIZE);
            return disable();
        }
        uint8_t *base = vmm_phys_to_virt(phys);
        memset(base, 0, pages*PAGE_SIZE);
        q.desc = (vring_desc_t *)base;
        q.avail = (vring_avail_t *)(base + avail);
        q.used = (vring_used_t *)(base + used);
        q.data = base + data;
        q.size = n;
        q.consumed = 0;
        q.avail->flags = 1; // VRING_AVAIL_F_NO_INTERRUPT
        q.desc[0].addr = (uintptr_t)phys + data;
        q.desc[0].flags = VRING_DESC_F_WRITE;
        __atomic_thread_fence(__ATOMIC_RELEASE);
        outl(q.port + VIRTIO_REG_QUEUE_ADDRESS, (uint32_t)((uintptr_t)phys >> 12));
        status |= VIRTIO_STATUS_DRIVER_OK;
        outb(q.port + VIRTIO_REG_DEVICE_STATUS, status);
        if (inb(q.port + VIRTIO_REG_DEVICE_STATUS) != status) return disable();
        return 0;
    }
    return -ENODEV;
}

static int fetch(uint8_t *dst, unsigned bytes) {
    unsigned slot = q.consumed % q.size;
    q.desc[0].len = bytes;
    q.avail->ring[slot] = 0;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    q.avail->idx = (uint16_t)(q.consumed + 1);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    outw(q.port + VIRTIO_REG_QUEUE_NOTIFY, 0);

    // Interrupts may be masked by the syscall entry path. Do not rely on ticks.
    for (unsigned spin = 0; spin < 1000000; spin++) {
        uint16_t completed = q.used->idx;
        if (completed == q.consumed) {
            __asm__ volatile("pause");
            continue;
        }
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t n = q.used->ring[slot].len;
        if (completed != (uint16_t)(q.consumed + 1) ||
            q.used->ring[slot].id != 0 || !n || n > bytes) return disable();
        q.consumed = completed;
        memcpy(dst, q.data, n);
        memset(q.data, 0, n);
        return (int)n;
    }
    return disable();
}

int virtio_rng_read(void *buffer, size_t bytes) {
    if (!q.port) return -ENODEV;
    if (!spinlock_try_acquire(&busy)) return -EAGAIN;
    int rc = 0;
    uint8_t *dst = buffer;
    while (bytes) {
        int n = fetch(dst, bytes > PAGE_SIZE ? PAGE_SIZE : (unsigned)bytes);
        if (n < 0) { rc = n; break; }
        dst += n;
        bytes -= n;
    }
    spinlock_release(&busy);
    return rc;
}
