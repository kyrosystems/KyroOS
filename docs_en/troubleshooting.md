# Troubleshooting by symptom

## Build and boot

1. **Missing NASM or xorriso.** Run `command -v nasm xorriso` in the same shell as make. NASM assembles startup and xorriso builds the image.
2. **Old code after rebuilding.** Compare the ISO number, `etc/os-version` and QEMU command. Check the module path in `build/isodir/boot/limine/limine.conf`. Start a new VM using the new file. A running session retains its RAM copy.
3. **No serial output after Limine.** Check machine model, architecture, attached ISO and OVMF files. Use `--trace` and locate the first exception in cpu.log. A reset can be a consequence of an earlier fault.
4. **Only some commands survive installation.** Compare install and cold logs. Check for programs, modules, manifests and test scripts. Verify that the second boot had no ISO. Older images could omit files.

## Shell and programs

- **Command missing.** Inspect `echo "$PATH"`, try an absolute path and use `./name` for the current directory. Run `test -x ./name && echo ok`. Inspect the shebang and interpreter.
- **Immediate exit.** Run `program ; echo "$?"` and check loader messages and `readelf -lW` on the host. A linked file may still depend on a Linux dynamic loader.
- **Empty output.** Check open mode, write result and `print_flush()` before a blocking read or image replacement.
- **Waiting for EOF.** Close all copies of the writing end and check inheritance. Mark private descriptors `FD_CLOEXEC`. The libc select adapter uses poll with up to 16 slots.
- **Syntax errors.** Reduce the file to one block. Put `if ...; then` and `fi` on separate lines. The bash entry runs a limited shell. See [the grammar](shell.md).

## Networking, packages and drivers

Check `ifconfig` and DHCP, loopback using `posixcheck`, the host fixture using `--network` and public DNS and HTTPS using `--stable`, in that order. On SHA-256 failure check catalog and payload independently. KPM blocks removal of modified files intentionally. Preserve and compare changes with the published version. Keep verification enabled.

For `insmod` errors check identity, presence and unresolved imports via `nm -u` on the host. A similarly named Linux module is incompatible. For a crash, record the address with the matching ELF and keep reproduction inside a test VM.

## Minimal report

Record `git rev-parse HEAD`, ISO digest, QEMU version, firmware, RAM, disk controller, graphics and NIC model. Give exact steps from a clean boot, the expected result and the first missing marker. Attach only the necessary log excerpt with credentials and personal paths removed.
