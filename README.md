# KyroOS 26.11.14 Carbon

[English manual](docs_en/README.md) · [Документация на русском](docs_ru/README.md) · [ABI reference](abi/syscalls.md) · [POSIX coverage](abi/posix_matrix.md)

KyroOS is an experimental x86-64 operating system with a freestanding C kernel, a small C library and a Limine live image. The default login opens a text shell. The live root lives in RAM and loses changes at reboot. A fresh [KyroFS v3 installation](docs_en/installer.md) on a virtual IDE disk preserves files, accounts and KPM state across reboots. Use a disposable VM and keep real disks detached.

[GitHub Wiki](https://github.com/kyrosystems/KyroOS/wiki) · [Первый запуск](docs_ru/first_session.md) · [First session](docs_en/first_session.md) · [Porting software](docs_en/porting_applications.md) · [Stable registry](https://github.com/kyrosystems/kpm-stable) · [TODO](TODO.md)

## Carbon build 1859

- [Installation](docs_en/installer.md) checks FAT capacity and names before disk writes. Use `--user NAME` to choose the first ordinary account.
- [POSIX coverage](abi/posix_matrix.md) includes directory streams, eight directory-relative operations and UTC conversion. The [shell](docs_en/shell.md) supports function-local variables, positional arguments and `return`.
- [Networking](docs_en/networking.md) covers IPv4 and link-local IPv6 UDP. [HTTPS](docs_en/tls_https_status.md) verifies X.509 and TLS 1.3 signatures with a limited trust store. The image trusts ISRG Root X1, ISRG Root X2 and Sectigo Public Server Authentication Root E46.
- [KPM](docs_en/kpm.md) replaces the network catalog in one rename. Refreshing a source retires its omitted IDs without removing installed software. The default stable snapshot includes the native [gunzip port](ports/gunzip/README.md). Run `kpm install gunzip` as root after DHCP.

## Build and boot

Use GNU Make, GCC for x86-64, GNU ld, NASM, Python 3, xorriso and QEMU with SDL. The repository includes Limine. Run these commands from the repository root.

```sh
python3 tests/test_abi.py
python3 tools/kpm_repo.py
make -j4 all
make run
```

`make run` uses the ISO named by [version.h](src/include/version.h). Sign in as `user` for everyday tests or `root` for package and module management. These live accounts have no password. Never expose the guest as a trusted service.

## In the guest

```sh
posixcheck
bash /etc/shellcheck.sh demo
ifconfig
gears
```

Press Q or Esc to close the animated gears. The renderer is [KyroOS libGL](userspace/lib/libgl/gl.c). The `bash` command runs the [supported script subset](docs_en/shell.md). Mesa GLU projection utilities are ported. [KyroVK](docs_en/graphics.md) can render on a physical Vulkan GPU through QEMU on Linux. Use `make run-gpu` to require acceleration or `make run-cpu` to run without the host renderer. Check `gpuinfo` and `gears --long` in the guest. The latter reports completed GPU frames. Native PCI GPU drivers, full Vulkan, GNU Bash and Mesa Gallium remain open.

The live and installed systems include a pinned [kpm-stable](docs_en/registry.md) snapshot. Search offline with `kpm search`. Root can install `kyro-script-demo` as soon as networking is available, before any manual update.

For a root session, try [KPM](docs_en/kpm.md) and a [loadable module](docs_en/lkm.md).

```sh
kpm search demo
kpm install kyro-demo
kyro-demo local
kpm verify kyro-demo
kpm remove kyro-demo
insmod pci_info
lsmod
rmmod pci_info
```

## Test from the host

```sh
python3 tests/run_qemu_tests.py
python3 tests/console_smoke.py --user user
python3 tests/console_smoke.py --persistence
python3 tests/console_smoke.py --network
```

The last command serves a small fixture on the host loopback interface. It checks a pinned catalog entry, rejects a corrupt download and runs the verified replacement. See [test details](docs_en/testing.md) and [current limitations](docs_en/limitations.md). For older images see [releases](https://github.com/kyrosystems/KyroOS/releases). The [BSD 3-Clause license](LICENSE) covers this project.


## Wiki

[Wiki home](wiki/Home.md) links to the bilingual manuals. Run `python3 tools/build_wiki.py` to export a standalone GitHub Wiki checkout under `build/wiki`. The command only writes local Markdown and checks internal links.
