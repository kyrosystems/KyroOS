# Debugging software rendering

Follow [the frame loop](graphics_applications.md). A blank frame usually warrants checking `glInitKyroOS`, viewport size, clipping and buffer swap in that order. For distorted geometry inspect the column-major multiplication in [gl.c](../userspace/lib/libgl/gl.c). For disappearing faces check depth clearing and indexing in [vulkan.c](../userspace/lib/libvulkan/vulkan.c). For diagonal tearing compare pitch to visible width.

Run `python3 tests/console_smoke.py`. Open the two PPM files in `build/test/console/std/` and check gear positions, occlusion and keyboard exit. This is a rendering regression test for [gears](graphics.md).

For [GPU mode](graphics.md) compare `gpuinfo` and `gears --long`. If a device is listed but the GPU frame count stays at zero, check for submission failures and direct buffer access. Run `python3 tests/test_host_gpu.py` on the host independently.
