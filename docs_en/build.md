# Build a live image

Run from the root of a Linux checkout. Install GNU Make, GCC, x86-64 GNU binutils, NASM, xorriso, Python 3 and QEMU for x86-64 with SDL. The kernel defaults to `x86_64-linux-gnu-gcc`. On an x86-64 host with GCC available as `gcc`, pass `TOOLCHAIN_PREFIX=`. Userspace uses native GCC.

The Bash, Mesa and text utility ports use the x86-64 GCC and G++ compilers, pkg-config, patch, tar, bzip2, gzip and xz. The first build downloads and checks pinned sources. To build offline, copy the populated source cache to the build host and point `KYRO_DISTFILES` at that directory. The default cache is `~/.cache/kyroos/distfiles`. See the recipes for [Bash](../ports/bash/README.md), [Mesa](../ports/mesa/README.md) and [text utilities](../ports/textutils/README.md) for the inputs.

```sh
python3 tools/kpm_repo.py
python3 tests/test_abi.py
make -j4 all
make run
```

The build links the kernel into `build/kernel/kyroos.elf`, places programs in `build/isodir/bin`, builds the Makefiles in `modules/*` and stages the [manifest catalog](kpm.md). Check `build/isodir/boot/limine/limine.conf` if a file is missing from the guest. Only listed modules get imported into the RAM root.

`make all` increments the build number in [version.h](../src/include/version.h) and writes `etc/os-version`. `make KEEP_BUILD=1 all` reuses that number and replaces the same ISO. Stop any VM using that image first. `make run` launches an existing ISO with E1000 networking, SDL and serial output. See [headless tests](testing.md).

Use `make run-gpu` for [accelerated graphics](graphics.md). The default `make run` builds the host renderer on demand and falls back to CPU rendering when unavailable. Use `make run-cpu` to skip the renderer.

With the shared source cache populated, run

```sh
KYRO_BASH_OFFLINE=1 MESA_PREPARE_FLAGS=--offline TEXTUTILS_FLAGS=--offline make -j4 KEEP_BUILD=1 all
```
