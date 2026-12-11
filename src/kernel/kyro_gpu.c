#include "kyro_gpu.h"
#include "virtio_gpu.h"
#include "spinlock.h"
#include "display.h"
#include "pci.h"
#include "vmm.h"
#include "scheduler.h"
#include "uaccess.h"
#include "errno.h"
#include "log.h"

static kg_bar *gpu;
static thread_t *owner;
static thread_t *native_owner;
static uint64_t native_started;
static spinlock_t native_busy;
static kg_frame pending;
static uint64_t started;

void kg_init(void) {
    for (pci_device_node_t *n = pci_devices; n; n = n->next) {
        pci_device_t *p = &n->device;
        if (p->vendor_id != 0x1af4 || p->device_id != 0x1110 ||
            p->bars[2].type || p->bars[2].size != KG_BAR_SIZE) continue;
        uint64_t base = p->bars[2].base;
        if (!base || base % KG_BAR_SIZE || base > PHYSICAL_ADDR_MASK - KG_BAR_SIZE) continue;
        uint16_t cmd = pci_config_read_word(p->bus,p->device,p->func,PCI_COMMAND);
        pci_config_write_word(p->bus,p->device,p->func,PCI_COMMAND,cmd | 2);
        // Dedicated supervisor mapping. Never expose a device BAR to a client.
        uintptr_t va = 0xfffffd0000000000ull;
        if (kernel_pml4->entries[(va >> 39) & 511] & PAGE_PRESENT) return;
        for (size_t i = 0; i < sizeof(kg_bar); i += PAGE_SIZE)
            vmm_map_page(kernel_pml4,(void *)(va+i),(void *)(base+i),
                         PAGE_PRESENT | PAGE_WRITE | (vmm_nx_supported ? PAGE_NO_EXEC : 0));
        kg_bar *bar = (kg_bar *)va;
        if (__atomic_load_n(&bar->magic,__ATOMIC_ACQUIRE) != KG_MAGIC) return;
        gpu = bar;
        klog(LOG_INFO,"KyroVK: host Vulkan queue connected");
        return;
    }
}

void kg_release(thread_t *t) {
    thread_t *expected = t;
    __atomic_compare_exchange_n(&native_owner, &expected, NULL, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    if (owner == t) owner = NULL;
}

static long native_control(uint64_t op, void *data, uint64_t pitch) {
    if (!virgl_available()) return -ENODEV;
    static const kg_info info = {KG_DEVICE_VIRGL, 0x1af4, 0x1050, "VirGL (virtio-gpu PCI)"};
    if (op == DISPLAY_GPU_INFO) return copy_to_user(data, &info, sizeof(info));
    if (!spinlock_try_acquire(&native_busy)) return -EBUSY;
    long rc = -EINVAL;
    thread_t *self = get_current_thread();
    thread_t *holder = __atomic_load_n(&native_owner, __ATOMIC_ACQUIRE);
    if (op == DISPLAY_GPU_SUBMIT) {
        if (holder && timer_get_ticks() - native_started <= 200) rc = -EBUSY;
        else {
            kg_request r;
            __atomic_store_n(&native_owner, NULL, __ATOMIC_RELEASE);
            rc = copy_from_user(&r, data, sizeof(r)) ? -EFAULT : virgl_frame_submit(&r);
            if (!rc) {
                native_started = timer_get_ticks();
                __atomic_store_n(&native_owner, self, __ATOMIC_RELEASE);
            }
        }
    } else if (op == DISPLAY_GPU_READ && holder == self) {
        rc = virgl_frame_read(data, pitch);
        __atomic_store_n(&native_owner, NULL, __ATOMIC_RELEASE);
    }
    spinlock_release(&native_busy);
    return rc;
}

long kg_control(uint64_t op, void *data, uint64_t pitch) {
    if (!gpu) return native_control(op, data, pitch);
    if (op == DISPLAY_GPU_INFO) return copy_to_user(data,&gpu->info,sizeof(kg_info));
    thread_t *self = get_current_thread();
    uint32_t state = __atomic_load_n(&gpu->state,__ATOMIC_ACQUIRE);
    if (owner && timer_get_ticks() - started > 200) owner = NULL;
    if (op == DISPLAY_GPU_SUBMIT) {
        if (owner || state == KG_PENDING) return -EBUSY;
        kg_request r;
        if (copy_from_user(&r,data,sizeof(r))) return -EFAULT;
        kg_frame f = r.frame;
        if (!f.width || !f.height || f.width > KG_WIDTH || f.height > KG_HEIGHT ||
            f.vertices > KG_MAX_VERTICES || f.draws > KG_MAX_DRAWS) return -EINVAL;
        if (copy_from_user(gpu->draws,r.draws,f.draws*sizeof(kg_draw)) ||
            copy_from_user(gpu->vertices,r.vertices,f.vertices*sizeof(kg_vertex))) return -EFAULT;
        pending = gpu->frame = f;
        owner = self;
        started = timer_get_ticks();
        __atomic_store_n(&gpu->state,KG_PENDING,__ATOMIC_RELEASE);
        return 0;
    }
    if (op != DISPLAY_GPU_READ || owner != self) return -EINVAL;
    if (state == KG_PENDING) return -EAGAIN;
    owner = NULL;
    if (state != KG_DONE) return -EIO;
    size_t row = pending.width * 4;
    if (pitch < row || pitch > 65536 || pitch % 4) return -EINVAL;
    if (validate_user_write(data,(pending.height-1)*pitch+row)) return -EFAULT;
    // Keep the bulk transfer out of the byte-at-a-time kernel memcpy.
    for (unsigned y = 0; y < pending.height; y++) {
        void *dst = (char *)data + y*pitch;
        const void *src = gpu->pixels + y*pending.width;
        size_t count = pending.width;
        __asm__ volatile("cld; rep movsl" : "+D"(dst), "+S"(src), "+c"(count) :: "memory");
    }
    return 0;
}
