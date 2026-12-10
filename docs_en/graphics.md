# Graphics and gears

Run `gears` from the console. Look for three rotating red, green and blue gears, a dark background and a timing display. Q or Esc returns to the shell. The 20-tooth gear drives two 10-tooth gears at twice its speed in the opposite direction. Motion follows timer ticks, so the rotation rate is independent of the frame counter.

[The demo](../userspace/gears/main.c) uses [native software GL](../userspace/lib/libgl/gl.c) and a [CPU rasterizer](../userspace/lib/libgl/rasterizer.c). It uses a subset of the fixed-function GL API. Only the projection part of Mesa GLU has been ported. Hardware acceleration and API conformance remain open. The default ISO starts a text session.

If the screen stays blank, check the serial messages for framebuffer and depth allocation failures. Then [compare two captured frames](testing.md). The QEMU check also exits the program and checks the serial completion marker.

## Frame presentation

After `gfx_init()` the client has a window or fullscreen surface. `gfx_flip()` and `glSwapBuffers()` present through the KyroVK queue and `vkQueuePresentKHR`. Window mode passes pixels to the compositor via `DISPLAY_PRESENT`. Fullscreen mode copies them into mapped display memory. Boot, panic and direct kernel framebuffer paths stay independent.

KyroVK has a single software queue and a single presentation image per process. `vkcube` creates a swapchain and uses the `vkRasterizeTriangle` extension. Flat GL faces share this incremental triangle implementation. Gradient interpolation remains in GL. Color rows follow the byte pitch while depth rows follow visible width. Clears and copies process 64-byte blocks with a scalar tail.

`gpuinfo` reports PCI hardware, aperture size and the active software renderer. A BAR aperture does not establish dedicated video memory capacity. KyroVK runs on the CPU. SPIR-V, hardware queues, complete Vulkan support and upstream Mesa remain open work.

## Measurement

Run `python3 tests/console_smoke.py --bench --iso FILE.iso`. It renders 24 frames without a frame-rate cap. Divide `fps_x100` by 100. Repeat with the same resolution, VGA model, accelerator and host load. In QEMU at 1280×800, build 1843 measured 2.42 and 2.47 FPS. Build 1844 measured 8.72 and 8.48 FPS. These measurements cover a single scene in emulation. Repeat without `--bench` to compare screenshots of both graphics demos.

## Mesa GLU projection utilities

[glu.c](../userspace/lib/libgl/glu.c) uses the Mesa GLU 9.0.3 projection code. See [source notices](../THIRD_PARTY.md) for the license and archive digest. The port provides `gluPerspective`, `gluLookAt`, `gluOrtho2D`, `gluProject`, `gluUnProject`, `gluUnProject4` and `gluPickMatrix`. Run `gears --check` to test projection, unprojection and singular matrix rejection. GLU uses the native GL implementation. Gallium, Zink and Lavapipe are still pending.

## QEMU captures

![gears](../docs_assets/gears.png)

![vkcube](../docs_assets/vkcube.png)
