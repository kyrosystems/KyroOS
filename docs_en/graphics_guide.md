# Debugging software rendering

Follow [the frame loop](graphics_applications.md). A blank frame usually warrants checking `glInitKyroOS`, viewport size, clipping and buffer swap in that order. For distorted geometry inspect the column-major multiplication in [gl.c](../userspace/lib/libgl/gl.c). For disappearing faces check depth clearing and indexing in [rasterizer.c](../userspace/lib/libgl/rasterizer.c). For diagonal tearing compare pitch to visible width.

Run `python3 tests/console_smoke.py`. Open the two PPM files in `build/test/console/std/` and check gear positions, occlusion and keyboard exit. This is a rendering regression test for [gears](graphics.md).
