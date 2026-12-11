/* Rage 128 Pro PF and Radeon RV100 QY. Programmed I/O to the 2D engine. The firmware owns the
 * display timing. All coordinates refer to its existing linear scanout. */
#include "ati2d.h"
#include "fb.h"
#include "log.h"
#include "pci.h"
#include "spinlock.h"
#include "vmm.h"

enum {
    MC_FB_LOCATION = 0x0148, CONFIG_MEMSIZE = 0x00f8,
    RBBM_STATUS = 0x0e40, GUI_STAT = 0x1740, PC_NGUI_CTLSTAT = 0x0184, SRC_PITCH_OFFSET = 0x1428, DST_PITCH_OFFSET = 0x142c,
    SRC_Y_X = 0x1434, DST_Y_X = 0x1438, DST_HEIGHT_WIDTH = 0x143c,
    DP_GUI_MASTER_CNTL = 0x146c, DP_BRUSH_FRGD_CLR = 0x147c,
    DP_CNTL = 0x16c0, DP_WRITE_MASK = 0x16cc, DEFAULT_SC_BOTTOM_RIGHT = 0x16e8,
    DSTCACHE_CTLSTAT = 0x1714
};
enum {
    LOCAL_PITCHES = 3, DST_32BPP = 6 << 8, SOLID_BRUSH = 13 << 4,
    NO_BRUSH = 15 << 4, SRC_COLOR = 3 << 12, SRC_VRAM = 2 << 24,
    NO_COLOR_COMPARE = 1 << 28, COPY_SOURCE = 0xcc << 16, COPY_BRUSH = 0xf0 << 16
};

static volatile uint32_t *mmio;
static spinlock_t engine_lock;
static bool available;
static uint32_t width, height, pitch_offset;
static unsigned status_reg, cache_reg, flush_bits;

static void put(unsigned reg, uint32_t value) { mmio[reg / 4] = value; }
static uint32_t get(unsigned reg) { return mmio[reg / 4]; }

static bool wait_for(unsigned reg, uint32_t mask, uint32_t expected) {
    for (unsigned i = 0; i < 100000; ++i) {
        if ((get(reg) & mask) == expected) return true;
        __asm__ volatile("pause");
    }
    __atomic_store_n(&available, false, __ATOMIC_RELEASE);
    return false;
}

static bool submit(bool copy, unsigned x, unsigned src, unsigned dst,
                 unsigned w, unsigned h, uint32_t color) {
    if (!w || !h || x >= width || w > width - x ||
        dst >= height || h > height - dst || (copy && (src >= height || h > height - src)))
        return false;
    /* Idle with the full 64-entry FIFO before programming either operation.
     * Drain WC framebuffer stores before the engine reads the source. */
    __asm__ volatile("sfence" ::: "memory");
    if (!wait_for(status_reg, 0x8000007f, 64)) return false;
    put(DEFAULT_SC_BOTTOM_RIGHT, ((height-1) << 16) | (width-1));
    put(DP_GUI_MASTER_CNTL, LOCAL_PITCHES | DST_32BPP | NO_COLOR_COMPARE |
        (copy ? NO_BRUSH | SRC_COLOR | SRC_VRAM | COPY_SOURCE : SOLID_BRUSH | COPY_BRUSH));
    put(DST_PITCH_OFFSET, pitch_offset);
    put(DP_WRITE_MASK, 0xffffffffu);
    bool reverse = copy && dst > src && dst - src < h;
    put(DP_CNTL, reverse ? 1 : 3);
    if (copy) {
        put(SRC_PITCH_OFFSET, pitch_offset);
        put(SRC_Y_X, ((src + (reverse ? h-1 : 0)) << 16) | x);
    } else {
        put(DP_BRUSH_FRGD_CLR, color);
    }
    put(DST_Y_X, ((dst + (reverse ? h-1 : 0)) << 16) | x);
    put(DST_HEIGHT_WIDTH, (h << 16) | w);
    if (!wait_for(status_reg, 0x8000007f, 64)) return false;
    put(cache_reg, get(cache_reg) | flush_bits);
    return wait_for(cache_reg, 1u << 31, 0);
}

bool ati2d_active(void) { return __atomic_load_n(&available, __ATOMIC_ACQUIRE); }

static bool blit(bool copy, unsigned x, unsigned src, unsigned dst, unsigned w,
                 unsigned h, uint32_t color) {
    uint64_t flags = spinlock_acquire_irqsave(&engine_lock);
    bool ok = ati2d_active() && submit(copy, x, src, dst, w, h, color);
    spinlock_release_irqrestore(&engine_lock, flags);
    return ok;
}
bool ati2d_fill_rows(uint32_t y, uint32_t rows, uint32_t color) {
    return blit(false, 0, 0, y, width, rows, color);
}
bool ati2d_clear(uint32_t color) { return ati2d_fill_rows(0, height, color); }
bool ati2d_scroll(uint32_t src_y, uint32_t dst_y, uint32_t rows) {
    return blit(true, 0, src_y, dst_y, width, rows, 0);
}

void ati2d_init(void) {
    const fb_info_t *fb = fb_get_info();
    if (!fb->address || fb->bpp != 32 || fb->width < 4 || fb->height < 2 ||
        fb->width >= 8192 || fb->height >= 8192 || fb->pitch < fb->width * 4 ||
        fb->pitch % 32) return;
    uint64_t phys = (uintptr_t)vmm_virt_to_phys((void *)fb->address);
    uint64_t bytes = (uint64_t)fb->pitch * fb->height;
    for (pci_device_node_t *node = pci_devices; node; node = node->next) {
        const pci_device_t *p = &node->device;
        bool rage128 = p->device_id == 0x5046;
        if (p->vendor_id != 0x1002 || (!rage128 && p->device_id != 0x5159) || p->class_code != 3 ||
            p->bars[0].type || !p->bars[0].base || phys < p->bars[0].base ||
            p->bars[2].type || !p->bars[2].base || p->bars[2].base % PAGE_SIZE ||
            p->bars[2].size < 2 * PAGE_SIZE ||
            !(pci_config_read_word(p->bus,p->device,p->func,PCI_COMMAND) & 2)) continue;
        uint64_t off = phys - p->bars[0].base;
        if (rage128 ? (off % 32 || off / 32 >= (1u << 21) || fb->pitch / 32 >= 1024)
                    : (off % 1024 || fb->pitch % 64 || fb->pitch / 64 >= 256)) continue;
        if (off > p->bars[0].size || bytes > p->bars[0].size - off) continue;
        uintptr_t va = 0xfffffc8000000000ull;
        if (kernel_pml4->entries[(va >> 39) & 511] & PAGE_PRESENT) return;
        for (unsigned i = 0; i < 2 * PAGE_SIZE; i += PAGE_SIZE)
            vmm_map_page(kernel_pml4,(void *)(va+i),(void *)(p->bars[2].base+i),
                         PAGE_PRESENT | PAGE_WRITE | (1u<<3) | (1u<<4) |
                         (vmm_nx_supported ? PAGE_NO_EXEC : 0));
        mmio = (volatile uint32_t *)va;
        uint64_t vram = get(CONFIG_MEMSIZE);
        uint64_t base = rage128 ? 0 : (uint64_t)(get(MC_FB_LOCATION) & 0xffff) << 16;
        if (off + bytes > vram || base + off + bytes > (1ull << 32)) { mmio = 0; return; }
        if (rage128) {
            /* Pitch in eight pixels, offset in 32 bytes. */
            pitch_offset = ((fb->pitch / 32) << 21) | (off >> 5);
            status_reg = GUI_STAT;
            cache_reg = PC_NGUI_CTLSTAT;
            flush_bits = 0xff;
        } else {
            /* Pitch in 64 bytes, offset in 1 KiB of GPU address space. */
            pitch_offset = ((fb->pitch / 64) << 22) | ((base + off) >> 10);
            status_reg = RBBM_STATUS;
            cache_reg = DSTCACHE_CTLSTAT;
            flush_bits = 5;
        }
        width = fb->width;
        height = fb->height;

        /* Read back both commands in the scanout before enabling acceleration.
         * Restore both touched pixels before the regular console takes over. */
        volatile uint32_t *a = (volatile uint32_t *)(fb->address + bytes - 2*fb->pitch);
        volatile uint32_t *b = a + fb->pitch / 4;
        uint32_t saved_a = *a, saved_b = *b;
        *a = 0; *b = 0;
        uint32_t pattern = 0x003157a9;
        bool ok = submit(false, 0, 0, height-2, 1, 1, pattern) && *a == pattern &&
                  submit(true, 0, height-2, height-1, 1, 1, 0) && *b == pattern;
        *a = saved_a; *b = saved_b;
        if (!ok) { mmio = 0; klog(LOG_WARN,"ATI: 2D readback failed"); return; }
        __atomic_store_n(&available, true, __ATOMIC_RELEASE);
        klog(LOG_INFO,"%s: native 2D fill and copy verified on scanout", rage128 ? "Rage128" : "RV100");
        return;
    }
}
