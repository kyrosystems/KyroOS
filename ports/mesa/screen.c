#include "pipe/p_screen.h"
#include "state_tracker/sw_winsys.h"
#include "softpipe/sp_public.h"
#include "null/null_sw_winsys.h"

struct pipe_screen *osmesa_create_screen(void)
{
    struct sw_winsys *winsys = null_sw_create();
    if (!winsys) return NULL;
    struct pipe_screen *screen = softpipe_create_screen(winsys);
    if (!screen) winsys->destroy(winsys);
    return screen;
}
