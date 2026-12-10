// VirtIO legacy PCI transport, split virtqueues, no offloads or merged buffers.
#include "virtio.h"
#include "port_io.h"
#include "log.h"
#include "pmm.h"
#include "vmm.h"
#include "heap.h"
#include "kstring.h"
#include "net.h"
#include "ipv6.h"
#include "arp.h"
#include "ip.h"
#include "spinlock.h"

#define VIRTIO_NET_F_MAC (1u << 5)
#define FRAME_SIZE 2048
#define HEADER_SIZE 10
#define MAX_BUFFERS 64

typedef struct {
    uint16_t size, count, consumed;
    void *phys;
    size_t pages;
    vring_desc_t *desc;
    vring_avail_t *avail;
    volatile vring_used_t *used;
    uint8_t *buffers;
    spinlock_t busy;
} net_queue_t;

typedef struct {
    net_dev_t net_dev;
    uint16_t port;
    net_queue_t rx, tx;
    bool in_flight[MAX_BUFFERS];
} virtio_net_t;

static void free_queue(net_queue_t *q) {
    if (!q->phys) return;
    for (size_t i=0; i<q->pages; ++i) pmm_free_page((uint8_t *)q->phys + i*PAGE_SIZE);
}

// The used ring starts on its own page. With 256 entries the descriptors
// alone fill one page, so a fixed two-page allocation corrupts adjacent DMA.
static bool alloc_queue(uint16_t port, unsigned index, net_queue_t *q) {
    outw(port + VIRTIO_REG_QUEUE_SELECT, index);
    unsigned n = inw(port + VIRTIO_REG_QUEUE_SIZE);
    if (n < 2 || n > 32768 || (n & (n-1))) return false;
    q->size = n;
    q->count = index ? n/2 : n;
    if (q->count > MAX_BUFFERS) q->count = MAX_BUFFERS;
    size_t avail = n * sizeof(vring_desc_t);
    size_t used = ALIGN_UP(avail + sizeof(vring_avail_t) + 2*(n+1), PAGE_SIZE);
    size_t data = ALIGN_UP(used + sizeof(vring_used_t) + n*sizeof(vring_used_elem_t) + 2, PAGE_SIZE);
    q->pages = ALIGN_UP(data + q->count*FRAME_SIZE, PAGE_SIZE) / PAGE_SIZE;
    q->phys = pmm_alloc_pages(q->pages);
    if (!q->phys || ((uintptr_t)q->phys >> 12) > UINT32_MAX) return false;
    uint8_t *base = vmm_phys_to_virt(q->phys);
    memset(base, 0, q->pages*PAGE_SIZE);
    q->desc = (vring_desc_t *)base;
    q->avail = (vring_avail_t *)(base + avail);
    q->used = (vring_used_t *)(base + used);
    q->buffers = base + data;
    q->avail->flags = 1; // VRING_AVAIL_F_NO_INTERRUPT, polled by net_poll().
    for (unsigned i=0; i<q->count; ++i) {
        uintptr_t addr = (uintptr_t)q->phys + data + i*FRAME_SIZE;
        if (index == 0) {
            q->desc[i] = (vring_desc_t){addr, FRAME_SIZE, VRING_DESC_F_WRITE, 0};
            q->avail->ring[i] = i;
        } else {
            // Legacy TX requires a separate header descriptor.
            q->desc[2*i] = (vring_desc_t){addr, HEADER_SIZE, VRING_DESC_F_NEXT, 2*i+1};
            q->desc[2*i+1].addr = addr + HEADER_SIZE;
        }
    }
    if (!index) q->avail->idx = q->count;
    return true;
}

static void publish(net_queue_t *q, uint16_t id) {
    uint16_t idx = q->avail->idx;
    q->avail->ring[idx % q->size] = id;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    q->avail->idx = idx + 1;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static void virtio_net_send_packet(net_dev_t *dev, const uint8_t *data, size_t len) {
    virtio_net_t *vn = (virtio_net_t *)dev;
    net_queue_t *q = &vn->tx;
    if (len > FRAME_SIZE-HEADER_SIZE) { dev->tx_errors++; return; }
    uint64_t flags = spinlock_acquire_irqsave(&q->busy);
    uint16_t end = q->used->idx;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    while (q->consumed != end) {
        uint32_t id = q->used->ring[q->consumed++ % q->size].id;
        if ((id & 1) || id/2 >= q->count || !vn->in_flight[id/2]) dev->tx_errors++;
        else vn->in_flight[id/2] = false;
    }
    unsigned slot = 0;
    while (slot < q->count && vn->in_flight[slot]) ++slot;
    if (slot == q->count) {
        dev->tx_dropped++;
    } else {
        vn->in_flight[slot] = true;
        memcpy(q->buffers + slot*FRAME_SIZE + HEADER_SIZE, data, len);
        q->desc[2*slot+1].len = len;
        publish(q, 2*slot);
        outw(vn->port + VIRTIO_REG_QUEUE_NOTIFY, 1);
        dev->tx_packets++;
        dev->tx_bytes += len;
    }
    spinlock_release_irqrestore(&q->busy, flags);
}

static void virtio_net_poll(net_dev_t *dev, uint8_t *buffer, size_t size) {
    (void)buffer;
    (void)size;
    virtio_net_t *vn = (virtio_net_t *)dev;
    net_queue_t *q = &vn->rx;
    if (!spinlock_try_acquire(&q->busy)) return;
    uint16_t end = q->used->idx;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    bool notify = false;
    while (q->consumed != end) {
        unsigned slot = q->consumed++ % q->size;
        uint32_t id = q->used->ring[slot].id;
        uint32_t total = q->used->ring[slot].len;
        if (id >= q->count) { dev->rx_errors++; continue; }
        if (total >= HEADER_SIZE+sizeof(ethernet_header_t) && total <= FRAME_SIZE) {
            uint8_t *frame = q->buffers + id*FRAME_SIZE + HEADER_SIZE;
            size_t len = total - HEADER_SIZE;
            dev->rx_packets++;
            dev->rx_bytes += len;
            uint16_t type = __builtin_bswap16(((ethernet_header_t *)frame)->ether_type);
            size_t h = sizeof(ethernet_header_t);
            if (type == 0x0806) arp_handle_packet(frame+h, len-h);
            else if (type == 0x86dd) ipv6_receive(dev, frame, len);
            else if (type == 0x0800) ip_handle_packet(dev, frame+h, len-h);
        } else dev->rx_errors++;
        publish(q, id);
        notify = true;
    }
    if (notify) outw(vn->port + VIRTIO_REG_QUEUE_NOTIFY, 0);
    spinlock_release(&q->busy);
}

void virtio_net_init(pci_device_t *dev) {
    if (dev->device_id != 0x1000 || !dev->bars[0].type || !dev->bars[0].base ||
        dev->bars[0].size < 26 || dev->bars[0].base > 0xffff-25) return;
    uint16_t port = dev->bars[0].base;
    uint16_t cmd = pci_config_read_word(dev->bus,dev->device,dev->func,PCI_COMMAND);
    pci_config_write_word(dev->bus,dev->device,dev->func,PCI_COMMAND,cmd | 5);
    outb(port + VIRTIO_REG_DEVICE_STATUS, 0);
    if (inb(port + VIRTIO_REG_DEVICE_STATUS)) return;
    uint8_t status = VIRTIO_STATUS_ACKNOWLEDGE;
    outb(port + VIRTIO_REG_DEVICE_STATUS, status);
    status |= VIRTIO_STATUS_DRIVER;
    outb(port + VIRTIO_REG_DEVICE_STATUS, status);
    if (!(inl(port + VIRTIO_REG_DEVICE_FEATURES) & VIRTIO_NET_F_MAC)) goto fail;
    outl(port + VIRTIO_REG_GUEST_FEATURES, VIRTIO_NET_F_MAC);
    virtio_net_t *vn = kmalloc(sizeof(*vn));
    if (!vn) goto fail;
    memset(vn, 0, sizeof(*vn));
    vn->port = port;
    net_dev_t *nic = &vn->net_dev;
    for (int i=0; i<6; i++) nic->mac_addr[i] = inb(port + 0x14 + i);
    if (!alloc_queue(port, 0, &vn->rx) || !alloc_queue(port, 1, &vn->tx)) {
        free_queue(&vn->rx);
        free_queue(&vn->tx);
        kfree(vn);
        goto fail;
    }
    __atomic_thread_fence(__ATOMIC_RELEASE);
    outw(port + VIRTIO_REG_QUEUE_SELECT, 0);
    outl(port + VIRTIO_REG_QUEUE_ADDRESS, (uintptr_t)vn->rx.phys >> 12);
    outw(port + VIRTIO_REG_QUEUE_SELECT, 1);
    outl(port + VIRTIO_REG_QUEUE_ADDRESS, (uintptr_t)vn->tx.phys >> 12);
    status |= VIRTIO_STATUS_DRIVER_OK;
    outb(port + VIRTIO_REG_DEVICE_STATUS, status);
    // Keep published DMA pages reserved even if the device stops responding.
    if (inb(port + VIRTIO_REG_DEVICE_STATUS) != status) goto fail;
    outw(port + VIRTIO_REG_QUEUE_NOTIFY, 0);
    nic->send_packet = virtio_net_send_packet;
    nic->receive_packet = virtio_net_poll;
    nic->mtu = 1500;
    nic->flags = IFF_UP | IFF_RUNNING;
    net_register_device(nic);
    klog(LOG_INFO, "virtio-net: Link Up. MAC: %02x:%02x:%02x:%02x:%02x:%02x",
         nic->mac_addr[0],nic->mac_addr[1],nic->mac_addr[2],
         nic->mac_addr[3],nic->mac_addr[4],nic->mac_addr[5]);
    return;
fail:
    outb(port + VIRTIO_REG_DEVICE_STATUS, VIRTIO_STATUS_FAILED);
    klog(LOG_ERROR, "virtio-net: could not initialize legacy PCI device.");
}
