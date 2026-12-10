#include <kyroolib.h>
#include <kyroos_gfx.h>

int main(int argc, char **argv) {
    if (argc > 1 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        print("Usage: gradient_demo\nAnimated color gradient; Esc or q exits.\n");
        print_flush();
        return 0;
    }
    if (gfx_init() != 0) return 1;
    uint32_t phase = 0;
    for (;;) {
        gfx_event_t event;
        while (gfx_poll_event(&event))
            if (event.type == GFX_EVENT_KEY_DOWN &&
                (event.data1 == 27 || event.data1 == 'q' || event.data1 == 3)) return 0;
        gfx_clear_gradient(0xff000000u | ((phase & 255u)*0x010101u),0x010001,0x000101);
        gfx_draw_string(12, 12, "Color cycling - Esc / q to close", 0xffffffff, 0xff18202a);
        gfx_flip();
        phase += 2;
        sleep_ms(20);
    }
}
