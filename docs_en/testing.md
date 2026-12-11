# Reproduce the checks

```sh
python3 tests/test_abi.py
python3 tests/test_kpm_repo.py
python3 tests/run_qemu_tests.py
python3 tests/console_smoke.py --user user
python3 tests/console_smoke.py --network
```

The ABI test regenerates the header and reference, verifies frozen numbers and checks for drift. Boot tests require a complete passing `SELFTEST_SUMMARY`. Select an image explicitly with `--iso file.iso` on QEMU tests. The default is the most recently modified ISO.

The console test logs in through QMP, runs `posixcheck`, exercises script arguments and KPM, compares two rendered frames and exits `gears`. Root loads and unloads both example modules. The user run checks rejection of an unprivileged install. `--network` adds a local HTTP server bound to 127.0.0.1 and downloads through QEMU user networking at 10.0.2.2. No public server is required.

Inspect `build/test/console/std/serial.log`, `gears0.ppm` and `gears1.ppm`. Variants use `-user` and `-uefi` suffixes. Use `--trace` to capture exceptions. `desktop_smoke.py` expects a separate historical desktop configuration.

Network mode checks duplicate-ID rejection before publication, a two-entry import and a corrupt payload. Frame comparison excludes the top 48 rows containing the timing display.

## Choosing a test

| Host command | Coverage | First diagnostics |
|---|---|---|
| `python3 tests/console_smoke.py --ports` | Compile, install and run C, C++, Rust and NASM | Host compilers, NASM and serial PORT markers |
| `python3 tests/console_smoke.py --installer` | Fresh temporary disk, installation and boot with no ISO | Check install then cold logs |
| `python3 tests/console_smoke.py --bench` | Render 24 gears frames | Resolution, ISO number and fps_x100 |
| `python3 tests/test_tls.py` | Local OpenSSL and malformed records | Python ssl and cryptography, C compiler |
| `python3 tests/console_smoke.py --stable` | Download the public GitHub index and sample | DHCP, DNS, catalog pin and file digest |

Normal runs check Mesa GLU projection and compare gears and vkcube frames outside timing overlays. Do not run two tests with the same artifact directory concurrently. Select a specific ISO with `--iso`. Report the build ID, arguments and events preceding the first exception. Redact secrets before sharing logs.

## Build 1853 checks

| Command | Expected result |
|---|---|
| `python3 tests/console_smoke.py --persistence --kvm` | Disposable install, three disk boots, locked login and old password denial, new password login and previous checkpoint recovery |
| `python3 tests/console_smoke.py --no-rng --kvm` | TLS stops before key exchange without VirtIO-RNG and RDRAND |
| `python3 tests/test_dns.py` | Forged and truncated DNS replies rejected |
| `python3 tests/test_inet.py` | IPv4 and IPv6 conversion compared with Python |
| `python3 tests/test_lkm.py --kvm` | Wrong ABI, failed initialization and busy-module protection |
| `python3 tests/test_gunzip.py` | Header validation, decoding and corrupt gzip streams |
| `python3 tests/console_smoke.py --network --gpu --kvm` | Local HTTP, KPM dependencies, rollback, gunzip and six accelerated apps |

Omit `--kvm` for software emulation. The `--gpu` option requires [host Vulkan support](graphics.md). The separate `--stable` scenario contacts GitHub, installs before the first update and checks catalog refresh.

## Additional checks

| Command | Coverage |
|---|---|
| `python3 tests/test_utc.py` | 4,104 UTC dates, overflow, the 2038 boundary and pre-epoch values |
| `python3 tests/console_smoke.py --tls-clock --kvm` | GitHub with a guest clock set before certificate validity |
| `python3 tests/test_ipv6.py` | E1000, neighbor discovery, address conflict, 320 echo requests and UDP |
| `python3 tests/test_ipv6.py --nic virtio` | The same checks on VirtIO Net with descriptor reuse |
| `python3 tests/test_installer_preflight.py --kvm` | Temporary disks, four rejections without modifying data, FAT aliases and custom login |
| `python3 tests/test_kpm_snapshot.py` | Failed publication, source-specific withdrawal, corruption and capacity checks |
| `python3 tests/test_ati2d.py --kvm` | ATI RV100 and Rage 128 console pixel comparison |
| `python3 tests/test_virtio_gpu.py --kvm --iso FILE.iso` | VirGL triangle, depth, scanout and animated gears using the host render node |
| `python3 tests/console_smoke.py --gallium --user user --kvm` | Mesa triangle readback, moving gears and 24 completed frames |
| `python3 tests/test_ipv6_routing.py --kvm` | UDP and unicast forwarding across E1000 and VirtIO Ethernet segments |
| `python3 tests/test_ipv6_autoconf.py --kvm` | SLAAC, default router selection and lifetimes |
| `python3 tests/test_ipv6_autoconf.py --slirp --kvm` | Address and default route from QEMU user networking |
| `python3 tests/test_ipv6_advertise.py --kvm` | Three KyroOS guests, router advertisements, withdrawal and routed UDP between two SLAAC hosts |
| `python3 ports/bash/test-guest.py build/ports/bash --kvm` | GNU Bash, Readline, process substitution and GNU reference outputs |
| `python3 tests/test_bash_upstream.py --kvm` | Compare complete outputs of GNU Bash suites and their .sub scripts with the pinned GNU references |

Under an ordinary user, `posixcheck` includes an extra check for denied search through `..` after a mode change. Compare counts for matching UIDs.
