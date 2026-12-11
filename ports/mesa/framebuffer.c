#include <GL/osmesa.h>
#include <errno.h>
#include <kyroos_gfx.h>
#include <stdio.h>

/* The KyroOS input helpers used by gears store syscall errors through this
 * entry point. OSMesa and application allocations share the same target musl. */
void __set_errno(int code) { errno = code; }

int glInitKyroOS(void)
{
    if (gfx_init()) return -1;
    OSMesaContext context = OSMesaCreateContextExt(OSMESA_BGRA, 24, 0, 0, NULL);
    if (!context) return -1;
    if (!OSMesaMakeCurrent(context, gfx_get_buffer(), GL_UNSIGNED_BYTE,
                           gfx_get_width(), gfx_get_height())) {
        OSMesaDestroyContext(context);
        return -1;
    }
    OSMesaPixelStore(OSMESA_ROW_LENGTH, gfx_get_pitch() / sizeof(uint32_t));
    OSMesaPixelStore(OSMESA_Y_UP, 0);
    printf("GL_RENDERER=%s GL_VERSION=%s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    return 0;
}

void glSwapBuffers(void)
{
    /* gears calls glFlush before drawing its CPU overlay. The Mesa offscreen
     * tracker has completed its software rendering and BGRA copy at that point. */
    gfx_flip();
}
