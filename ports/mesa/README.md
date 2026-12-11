# Gallium softpipe on KyroOS

The standard image builds two static x86-64 programs from upstream Mesa 10.6.9. `galliumcheck` renders a triangle using the Gallium pipe interface directly. `gears --gallium` launches `/bin/galliumgears`. It uses KyroOS's immediate-mode GL frontend with the same gear geometry, transforms and projection as `gears`. Mesa's TGSI vertex and fragment shaders, clipping, primitive setup, depth testing and softpipe rasterizer produce the pixels. The ordinary `gears` command still selects KyroVK when available.

## Build and run

From the repository root, install GNU Make, GCC and binutils for x86-64, NASM, Python 3, patch, tar and xz. The [standard ISO build](../../docs_en/build.md) also uses xorriso and the bundled Limine loader.

```sh
make -j4 all
make run
```

Sign in as `user`. Run `galliumcheck`, then `gears --gallium`. Press Q or Escape to exit the animation. `gears --gallium --bench` measures 24 frames, and `--long` measures 240. A successful software run reports `gpu_frames=0`. Use the default `gears` command for host Vulkan acceleration.

The smaller build target `make -j4 mesa` compiles the userspace prerequisites and stages both Mesa executables in `build/isodir/bin/`. Rebuild the ISO to use them at boot. `build/ports/mesa/libgallium.a` contains the driver and auxiliary code. See [triangle.c](triangle.c) and the [port Makefile](Makefile) for headers, target flags, byte layout, resource lifetime and static link order.

## Offline and repeat builds

The first fetch caches both archives in `~/.cache/kyroos/distfiles`. You can supply an absolute `KYRO_DISTFILES` directory. Every preparation verifies the SHA-256 values before using either archive. Keep the two files below to rebuild the Mesa portion without network access after `make clean`.

| Archive | SHA-256 |
| --- | --- |
| [mesa-10.6.9.tar.xz](https://archive.mesa3d.org/older-versions/10.x/10.6.9/mesa-10.6.9.tar.xz) | `b04c4de6280b863babc2929573da17218d92e9e4ba6272d548d135415723e8c3` |
| [musl-1.2.5.tar.gz](https://distfiles.alpinelinux.org/distfiles/v3.22/musl-1.2.5.tar.gz) | `a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4` |

```sh
make -j4 mesa MESA_PREPARE_FLAGS=--offline
python3 tests/console_smoke.py --iso KyroOS-VERSION.iso --gallium --user user --kvm
```

Replace the ISO name with the image built above. Omit `--kvm` to use QEMU software emulation. The test checks the black background and interpolated center of the triangle, checks visible red, green and blue gear faces in two different framebuffer captures, exits the animation through the keyboard, and runs the 24-frame benchmark. Shots and the serial log are in `build/test/console/std-user/gallium/kvm/`.

## Port details and limits

Upstream ships the generated format tables in the source tarball. The driver uses its C vertex translator, software TGSI and offscreen memory surfaces. The host GCC compiles against a private target header set. The link includes musl's math functions and numeric parser, KyroOS libc, and the KyroOS framebuffer presentation code. The resulting ELF uses native KyroOS entry points. The built-in source archives and hashes are listed in the [preparation script](prepare.py). The Mesa digest is published in the [upstream release notes](https://docs.mesa3d.org/relnotes/10.6.9.html).

This is a historical softpipe port. The demonstrated GL subset comes from KyroOS. A complete desktop OpenGL state tracker, a current Mesa release, Zink, llvmpipe and Lavapipe remain porting tasks. The port provides software rendering to a BGRA color buffer and a floating-point depth buffer. The framebuffer copy uses the pitch reported by the OS. Untrusted external shader compilation is outside the tested configuration. Upstream license notices ship in [the image](../../etc/mesa-licenses).
