# Desktop OpenGL and Gallium on KyroOS

The standard x86-64 image includes Mesa 10.6.9 with its GL dispatcher, fixed-function pipeline, GLSL compiler, Gallium state tracker, TGSI interpreter, softpipe driver and OSMesa offscreen API. In the guest, the context reports `GL_VERSION=3.0 Mesa 10.6.9` and `GL_RENDERER=Gallium 0.4 on softpipe`. Rendering executes on the guest CPU. KyroOS supplies the color buffer, keyboard and display presentation.

## Run the demos

| Guest command | What it exercises |
| --- | --- |
| `galliumcheck` | Creates a raw pipe context, runs TGSI vertex and fragment shaders and checks the clear value and interpolated center of a 64×64 triangle. |
| `gears --gallium --check-gl` | Creates an offscreen GL context, compiles and links GLSL 1.20 shaders, draws and verifies red foreground and blue background pixels. Runs without a display surface. |
| `gears --gallium` | Uses Mesa OpenGL to draw the three rotating, depth-tested gears to a BGRA surface. Press Q or Escape to exit. |
| `gears --gallium --bench` | Renders 24 frames at the active resolution. Use `--long` for 240. `gpu_frames=0` is expected for softpipe. |
| `gears` | Runs KyroOS's built-in GL frontend, using the existing host Vulkan path when available. |

## Build on Linux x86-64

Install GNU Make, GCC and G++, binutils (including GNU ar), pkg-config, Python 3, patch, tar, xz, and the [standard image build tools](../../docs_en/build.md). The release tarball includes generated parser, lexer and GL dispatch sources. The recipe compiles only the libraries it ships. LLVM, X11, host libGL and host Mesa development headers are unnecessary.

```sh
make -j4 all
make run
```

For just the SDK and guest programs, use `make -j4 mesa`. The binaries go to `build/isodir/bin/`, ready for the next ISO build. Mesa's library build uses up to eight jobs by default. Set `MESA_JOBS=2` on a memory-constrained builder. The recipe uses a temporary directory under `/tmp` because upstream autotools requires build paths without spaces. The finished SDK is relocatable.

Both source archives are verified by SHA-256 on every preparation. Set `KYRO_DISTFILES` to an absolute directory to override `~/.cache/kyroos/distfiles`. Keeping these two files permits a clean Mesa rebuild without downloading sources. The top-level userspace dependency also builds GNU Bash, which has its own [offline cache requirements](../bash/README.md).

| Archive | SHA-256 |
| --- | --- |
| [mesa-10.6.9.tar.xz](https://archive.mesa3d.org/older-versions/10.x/10.6.9/mesa-10.6.9.tar.xz) | `b04c4de6280b863babc2929573da17218d92e9e4ba6272d548d135415723e8c3` |
| [musl-1.2.5.tar.gz](https://distfiles.alpinelinux.org/distfiles/v3.22/musl-1.2.5.tar.gz) | `a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4` |

```sh
make -j4 mesa MESA_PREPARE_FLAGS=--offline
python3 tests/console_smoke.py --iso KyroOS-VERSION.iso --gallium --user user --kvm
```

Replace the ISO name with the image built above. Omit `--kvm` for QEMU software emulation. The test checks both rendering APIs, samples two screenshots for three visible gear colors and motion, sends the quit key and waits for the benchmark to finish. Screenshots and serial output are under `build/test/console/std-user/gallium/kvm/` when using KVM.

## Link another OpenGL program

The build places public Mesa and musl headers in `build/ports/mesa/sdk/include/`. The `lib/` subdirectory contains a complete static `libOSMesa.a`, native `libc.a` and x86-64 startup objects. KyroOS's musl adaptation supplies the executable entry point and system calls. A compiled client uses no ELF interpreter or host shared libraries.

The following example builds a standalone copy of the offscreen shader test. Run these commands from the repository root.

```sh
sdk=build/ports/mesa/sdk
gcc -O2 -mno-red-zone -fno-stack-protector -fno-pie -nostdinc \
    -isystem "$sdk/include" -isystem "$(gcc -print-file-name=include)" \
    -Dosmesa_check=main -c ports/mesa/check-gl.c -o build/ports/gl-test.o
python3 ports/mesa/link.py "$sdk" build/ports/gl-test build/ports/gl-test.o
```

For another C program, include `<GL/osmesa.h>` and define `GL_GLEXT_PROTOTYPES` before including the GL headers when using GLSL or extension functions. Allocate storage for four bytes per pixel, create a context with `OSMesaCreateContextExt` and bind the buffer with `OSMesaMakeCurrent`. Submit GL commands and call `glFinish` before reading the completed frame. Destroy the context with `OSMesaDestroyContext` when done. For presentation, the [framebuffer adapter](framebuffer.c) accounts for the native pitch and top-to-bottom row order. See the [complete shader test](check-gl.c) and [direct pipe example](triangle.c).

The upstream release includes a software implementation of desktop OpenGL. The version reported by the driver has been checked in the guest. The full Khronos conformance suite, modern Mesa releases, Zink, llvmpipe, Lavapipe, EGL and native GPU-specific 3D drivers remain separate work. The build uses a single-threaded softpipe context and disables the runtime-generated x86 vertex translator. The [build recipe](build-sdk.py) and [source patch](no-jit.patch) record the target settings. [Upstream release notes](https://docs.mesa3d.org/relnotes/10.6.9.html) · [Bundled notices](../../etc/mesa-licenses)
