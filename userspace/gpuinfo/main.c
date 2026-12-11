#include <kyroolib.h>
#include <kyrovk.h>
#include <procinfo.h>
#include <display.h>
#include <kyroos_gfx.h>

/* Read the live scanout after a complete present. Cover both retained frames
 * and a discarded frame followed by an explicit software fallback. */
static int check_swaps(void) {
    user_fb_info_t scanout;
    if (gfx_init() || gfx_get_fb_info(&scanout) || scanout.width < 8 || scanout.height < 8) {
        print("GPU swap check requires a fullscreen framebuffer\n");
        return 1;
    }
    const uint32_t background = 0xff123456, foreground = 0xffab3759;
    const unsigned inside = 3 * (scanout.pitch / 4) + 3;
    volatile const uint32_t *display = scanout.buffer;
    unsigned completed = kyrovk_completed();
    bool hardware = kyrovk_gpu() != NULL;
    for (unsigned discard = 0; discard < 2; discard++) {
        gfx_discard_after_swap(discard);
        gfx_clear(background);
        gfx_draw_rect(2, 2, 4, 4, foreground);
        gfx_flip();
        if (display[0] != background || display[inside] != foreground ||
            (!discard && gfx_get_buffer()[inside] != foreground)) goto failed;
    }
    if (hardware && kyrovk_completed() != completed + 2) goto failed;
    gfx_clear(background);
    gfx_get_buffer()[inside] = foreground;
    gfx_flip();
    if (display[0] != background || display[inside] != foreground) goto failed;
    print("GPU swap check passed: retained, discard, CPU fallback\n");
    return 0;
failed:
    print("GPU swap check failed\n");
    return 1;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--check-swap")) return check_swaps();
    if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print("Usage: gpuinfo [--check-swap | --help]\n");
        print("Display hardware GPU vendor, device model, VRAM aperture, and display resolution.\n");
        print_flush();
        return 0;
    }

    gpu_info_t info;
    memset(&info, 0, sizeof(info));

    if (get_gpu_info(&info) != 0) {
        print("gpuinfo: failed to query GPU hardware info from kernel\n");
        print_flush();
        return 1;
    }

    print("\033[1;36m============================================================\033[0m\n");
    print("\033[1;32m                 KyroOS GPU & Video Information             \033[0m\n");
    print("\033[1;36m============================================================\033[0m\n");

    printf("  \033[1;33mGPU Vendor\033[0m    : %s\n", info.vendor_name[0] ? info.vendor_name : "Unknown Vendor");
    printf("  \033[1;33mGPU Model\033[0m     : %s\n", info.model_name[0] ? info.model_name : "Unknown Display Device");
    printf("  \033[1;33mPCI Location\033[0m  : %02x:%02x.%x (Vendor: 0x%04x, Device: 0x%04x)\n",
           info.bus, info.slot, info.func, info.vendor_id, info.device_id);

    display_mode_t mode;
    if ((long)_syscall6(SYS_DISPLAY_CTL, DISPLAY_MODE_INFO, (uintptr_t)&mode, 0, 0, 0, 0) == 0)
        printf("  Console driver: %s\n", mode.driver);

    const kg_info *gpu = kyrovk_gpu();
    if (gpu && gpu->type == KG_DEVICE_VIRGL) printf("  Renderer      : %s / host OpenGL\n", gpu->name);
    else if (gpu) printf("  Renderer      : KyroVK host Vulkan / %s (%04x:%04x)\n",
                    gpu->name,gpu->vendor,gpu->device);
    else print("  Renderer      : KyroVK (software, CPU)\n");
    uint64_t vram_mb = info.vram_size_bytes / (1024 * 1024);
    if (vram_mb >= 1024) {
        printf("  \033[1;33mPCI aperture  \033[0m: %llu MB (~%llu GB)\n", vram_mb, vram_mb / 1024);
    } else {
        printf("  \033[1;33mPCI aperture  \033[0m: %llu MB\n", vram_mb);
    }

    if (info.bar0_base) {
        printf("  \033[1;33mPCI BAR0 Base\033[0m : 0x%llx\n", info.bar0_base);
    }
    if (info.bar1_base) {
        printf("  \033[1;33mPCI BAR1 Base\033[0m : 0x%llx\n", info.bar1_base);
    }

    printf("  \033[1;33mFramebuffer\033[0m   : %u x %u @ %u bpp (RGBA%s)\n",
           info.fb_width, info.fb_height, info.fb_bpp, (info.fb_bpp == 32) ? "8888" : "");
    print("\033[1;36m============================================================\033[0m\n");
    print_flush();

    return 0;
}
