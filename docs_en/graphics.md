# Graphics and gears

Run `gears` from the console. Look for three rotating red, green and blue gears, a dark background and a timing display. Q or Esc returns to the shell. The 20-tooth gear drives two 10-tooth gears at twice its speed in the opposite direction. Motion follows timer ticks, so the rotation rate is independent of the frame counter.

## Run with hardware acceleration

On build 1853 three consecutive runs on a Radeon RX 480 (RADV, KVM, 1280×800) reported 203.38, 192.00 and 192.00 FPS on the guest clock. All three completed 240 of 240 frames. The last run measured a median completion interval of 3.57 ms and p95 of 13.23 ms. Host rendering took 1.74 ms and 2.18 ms respectively. These observations cannot isolate the effect of batching from variations in host load.

Build 1850 supports host GPU rasterization in Linux QEMU. Install a C compiler, Vulkan headers and loader, a physical GPU driver supporting Vulkan 1.3 with dynamic rendering, `glslangValidator` and QEMU with `ivshmem-plain`. Building the ISO itself requires none of these additional GPU dependencies.

```sh
vulkaninfo --summary
qemu-system-x86_64 -device help | grep ivshmem-plain
make -j4 all
make run-gpu
```

Use `make run` for automatic CPU fallback on renderer startup failure, `make run-gpu` to require a working Vulkan device, and `make run-cpu` to skip the host renderer. All three try KVM first and TCG second. KVM accelerates the virtual CPU. The Vulkan path uses a separate KyroVK process. The native VirGL path below runs with a standalone ISO and a 3D-capable virtual GPU.

Sign in as `user` and run each program in turn.

```sh
gpuinfo
gears --long
gears
vkcube
cube3d
3d
gradient_demo
game
```

The GPU Model line identifies the virtual display adapter. Look for `KyroVK host Vulkan` and the physical device name on the Renderer line. Check for `gpu_frames=240` after the long run. Each increment confirms Vulkan completion and pixel readback. Zero means CPU rendering. Space switches between solid and wireframe modes in `vkcube`. In `game` use WASD and Q to quit.

## Run gears with the native virtio-gpu driver

A Linux QEMU build with OpenGL and virglrenderer can expose the standard PCI device `virtio-vga-gl`. KyroOS discovers its modern PCI capabilities, negotiates VirGL capset 1 and submits commands through the split control queue. A DRM render node with a working EGL driver supplies the host GPU. Check the node permissions and device vendor on the host.

```sh
ls -l /dev/dri/renderD*
cat /sys/class/drm/renderD128/device/vendor /sys/class/drm/renderD128/device/device
qemu-system-x86_64 -device virtio-vga-gl,help
qemu-system-x86_64 -machine accel=kvm:tcg -m 512M -cdrom KyroOS.iso \
  -vga none -device virtio-vga-gl -display sdl,gl=on -serial stdio
```

Replace `KyroOS.iso` with the built image. The driver first draws a green triangle on a red 64×64 target, reads the pixels back, checks depth ordering and tests the gradient shader. A successful boot prints `triangle readback` and `depth and gradient readback PASS` on the serial console. In the guest run `gpuinfo` and look for `VirGL (virtio-gpu PCI) / host OpenGL`. Run `gears --bench` for 24 frames or `gears` to watch the animation. The `gpu_frames` count records completed frames after GPU readback. KyroVK's Vulkan bridge takes priority when connected.

The native driver implements the KyroOS frame API for color and depth-tested triangles, lines, alpha-blended points and gradients. It keeps host vertex, color and depth resources across frames and recreates them when dimensions change. The guest still constructs geometry, transfers vertices, reads BGRA pixels into guest RAM and presents them through the current display surface. Raw framebuffer writes use the software path. This driver does not export a general-purpose DRM or Vulkan userspace ABI.

For a reproducible headless run, point the test at a DRM render node. It checks QEMU's open device, pixel readback, retained and discarded swap behavior, GPU frame counts and the three moving gears in captured display images.

```sh
python3 tests/test_virtio_gpu.py --kvm --iso KyroOS.iso --rendernode /dev/dri/renderD128
```

Drop `--kvm` to use QEMU's CPU emulator. A basic `virtio-vga` device has no VirGL 3D feature. If the driver cannot negotiate 3D or verify pixels, check QEMU's EGL messages, device model and the permissions on the selected render node. [VirtIO GPU device specification](https://docs.oasis-open.org/virtio/virtio/v1.3/os/virtio-v1.3-os.html) · [VirGL protocol definitions](https://gitlab.freedesktop.org/virgl/virglrenderer/-/blob/virglrenderer-1.3.0/src/virgl_protocol.h)

## Frame presentation

[KyroVK](../userspace/lib/libvulkan/accelerate.c) batches vertices after a frame clear. GL emits solid or interpolated triangles. The 2D library submits rectangles, lines, points, glyph coverage and gradients. The CPU handles model transforms, glyph selection and command preparation. At `gfx_flip()`, `glSwapBuffers()` or `vkQueuePresentKHR`, the [kernel driver](../src/kernel/kyro_gpu.c) checks ownership and user ranges and submits commands through BAR2 of a QEMU [ivshmem device](https://www.qemu.org/docs/master/system/devices/ivshmem.html).

The [host renderer](../tools/kyrovk/renderer.c) selects a discrete or integrated GPU, validates ranges and dispatches fixed shaders. Software Vulkan devices are excluded. The GPU rasterizes primitives, tests depth, interpolates, blends and clears. The image returns to the guest backbuffer via shared memory. Fullscreen presentation copies it to the virtual framebuffer. Windowed clients use `DISPLAY_PRESENT`.

The [protocol](../src/include/kyro_gpu.h) supports one queue, up to 3840×2160, 131072 vertices and 4096 draw groups per frame. Raw `gfx_get_buffer()` access during recording, overflow and renderer failure use the CPU fallback. Boot, kernel console and panic output stay independent. Bare-metal drivers, a full Vulkan ICD, guest shaders and direct scanout remain open. Use trusted guests and run the host process without root.

## Measurement

```sh
python3 tests/test_host_gpu.py
python3 tests/console_smoke.py --gpu
python3 tests/console_smoke.py --gpu --long
python3 tests/console_smoke.py --gpu --long --kvm
python3 tests/console_smoke.py --long
```

The host test checks pixels, depth, resizing and malformed input. Guest screenshots go to `build/test/console/std/gpu/`. Compare like-for-like virtual CPU configurations. The long benchmark runs 240 frames and measures guest clock ticks at 10 ms resolution.

With `--gpu --long --kvm`, open `build/test/console/std/gpu/kvm/bench-ISO_NAME/timings.json` using the ISO name without its extension. The adjacent `renderer.log` contains host monotonic timestamps in nanoseconds. Copy results before repeating. Omit the `kvm` component without KVM.

The `host_render` duration covers command validation, Vulkan work and pixel readback into shared memory. The `completion_interval` includes the guest work before the next submission. There are 239 intervals for 240 frames. Median describes a typical observation and p95 is the nearest-rank 95th percentile. Display latency requires separate measurement. Normal sessions skip profiling. The renderer combines adjacent groups using the same pipeline after validating primitive boundaries.

Run `python3 tests/console_smoke.py --bench --iso FILE.iso`. It renders 24 frames without a frame-rate cap. Divide `fps_x100` by 100. Repeat with the same resolution, VGA model, accelerator and host load. In QEMU at 1280×800, build 1843 measured 2.42 and 2.47 FPS. Build 1844 measured 8.72 and 8.48 FPS. These measurements cover a single scene in emulation. Repeat without `--bench` to compare screenshots of both graphics demos.

On build 1850 with a Radeon RX 480 (RADV) at 1280×800, a 240-frame guest run under QEMU TCG measured 8.89 FPS on the CPU and 53.69 FPS on the GPU. A separate KVM run with the same GPU recorded 206.89 FPS. Both GPU runs completed all 240 frames. These are headless scene throughput measurements from the guest clock. Monitor refresh is independent.

## GL primitive streams and gears

KyroOS GL accepts independent lines, triangles and quads and connected quad strips (`GL_QUAD_STRIP`). Keep adding vertices between `glBegin` and `glEnd` for a long mesh. The GL front end flushes batches of 96 vertices and retains the last pair of a strip for the next quad. Previously it discarded vertices beyond 2048. Run `python3 tests/test_gl_primitives.py` to check primitive order, incomplete tails and streams that span several batches.

Build 1858 draws the front and back faces of each gear with quad strips. At the same resolution and gear detail, the guest transforms 1932 vertices per frame, down from 2560 (24.5% fewer). Both versions submit 1280 triangles. On a Radeon RX 480 the resulting 1280×800 gear images matched pixel for pixel at rotations of 0°, 25°, 90°, 137°, 231° and 350°.

The following results come from six alternating runs on the same RX 480 with RADV, QEMU KVM and a 1280×800 guest. For each ISO, run `python3 tests/console_smoke.py --user user --gpu --kvm --long --iso IMAGE.iso`. Every run completed all 240 frames on the GPU. The two timing columns give the median of the three per-run medians.

| Build | Guest FPS per run | Median completion interval | Median host render time |
| --- | --- | --- | --- |
| 1856 | 258.06, 258.06, 258.06 | 2.62 ms | 1.20 ms |
| 1858 | 247.42, 275.86, 226.41 | 2.75 ms | 1.18 ms |

The median guest FPS fell from 258.06 to 247.42 in this sample. Other guest tests shared the host during measurement. The reduction in vertex processing did not produce a repeatable frame-rate gain in this configuration.

## Mesa GLU projection utilities

[glu.c](../userspace/lib/libgl/glu.c) uses the Mesa GLU 9.0.3 projection code. See [source notices](../THIRD_PARTY.md) for the license and archive digest. The port provides `gluPerspective`, `gluLookAt`, `gluOrtho2D`, `gluProject`, `gluUnProject`, `gluUnProject4` and `gluPickMatrix`. Run `gears --check` to test projection, unprojection and singular matrix rejection. GLU uses the native GL implementation. The softpipe path is described below. Zink and Lavapipe remain pending.

## QEMU captures

![gears](../docs_assets/gears.png)

![vkcube](../docs_assets/vkcube.png)

## Mesa Gallium softpipe

Run `galliumcheck` after login. A pass exercises a TGSI vertex and fragment shader, interpolates three vertex colors into a 64×64 render target, checks the clear value outside the triangle and reads the pixels back. Run `gears --gallium` to use softpipe for the visible gears. Q or Escape returns to the shell. `gears --gallium --bench` renders 24 frames and reports zero GPU completions for this software path.

The standard ISO includes the Mesa 10.6.9 GL dispatcher, GLSL compiler, Gallium state tracker, softpipe and OSMesa. The context reports OpenGL 3.0. Run `gears --gallium --check-gl` to compile GLSL 1.20, draw a triangle and check pixel values offscreen. KyroOS supplies the surface and presentation. For a build from a cached upstream archive, a guest screenshot check, compiler flags and supported interfaces, see the [Gallium port guide](../ports/mesa/README.md).

## Native ATI console acceleration

The kernel drives the 2D command registers on the Radeon RV100 QY (`1002:5159`) and Rage 128 Pro PF (`1002:5046`). With a compatible linear 32-bit boot framebuffer, the engine fills the screen and copies rows in video memory when text scrolls. Firmware supplies the initial display mode. At boot the driver writes two pixels with the fill and copy commands, reads both back, then restores them. A successful probe prints `native 2D fill and copy verified on scanout` on serial.

Run one model with `qemu-system-x86_64 -m 256M -cdrom IMAGE.iso -vga none -device ati-vga,model=rv100 -serial stdio`. Substitute `model=rage128p` for the other chip. Run `python3 tests/test_ati2d.py --iso IMAGE.iso --kvm` to compare cleared and scrolled console regions with the CPU framebuffer in a third VM. Physical boards require separate validation. For RX 480 3D rendering the supported path uses RADV on the host through KyroVK. [Native driver](../src/kernel/ati2d.c) · [QEMU ATI register model](https://github.com/qemu/qemu/blob/master/hw/display/ati.c)

## Fullscreen presentation

The default `gears` clears the whole framebuffer each frame. It opts into `gfx_discard_after_swap(true)`, allowing completed Vulkan pixels to go directly to the mapped display. At 1280×800 and four bytes per pixel this skips one 4,096,000-byte copy per completed fullscreen GPU frame. Applications that update only part of the previous image retain the default swap behaviour. Window surfaces still go through their compositor. Run `gpuinfo --check-swap` in the guest to check retained pixels, direct presentation and a raw-buffer write that switches rendering to the CPU.
