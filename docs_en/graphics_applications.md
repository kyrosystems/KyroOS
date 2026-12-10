# Writing a graphical program

Use the [application build guide](writing_applications.md) and [gears](../userspace/gears/main.c). Include `GL/gl.h`, `GL/glu.h` and `kyroos_gfx.h`. Abort if `glInitKyroOS()` returns nonzero. Read the actual dimensions with `gfx_get_width()` and `gfx_get_height()` before calling `glViewport`.

Set the projection, switch to model-view and enable `GL_DEPTH_TEST`. Clear both color and depth every frame. Rebuild object transformations from identity. Submit geometry between `glBegin` and `glEnd`, then call `glSwapBuffers`. Drain `gfx_poll_event` each frame and provide a keyboard exit. For direct framebuffer work respect row pitch, which may exceed width times pixel size.

Test with multiple framebuffer sizes. A timing overlay can change even on a stalled scene, so compare the scene below the overlay.
