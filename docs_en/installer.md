# Disk installation

**Installation overwrites partitions and data.** Use a disposable VM with one blank disk of at least 48 MiB. Disconnect physical disks. Use the [live image](build.md) for ordinary development.

Run `installer` as root. If multiple disks are detected, choose explicitly with e.g. `installer --device /dev/sda`. Check device and size before confirming. The `--yes` switch bypasses both questions. The automated test only uses it on a newly created temporary file.

The [installer](../userspace/installer/main.c) writes an MBR, Limine and a FAT32 boot partition and formats the second partition as KyroFS. It adds programs, KPM manifests, the script fixture and kernel modules to the boot configuration. The running root still lives in RAM. User files and package changes do not persist across reboots. The installed image uses the root and kyro test accounts.

## Reproduce

Run `python3 tests/console_smoke.py --installer` on the host. It creates a blank 128 MiB IDE disk, checks the MBR, detaches the ISO and starts a fresh VM to exercise applications from disk. For UEFI append `--uefi-code "$OVMF_CODE" --uefi-vars "$OVMF_VARS"` with matching OVMF files. Logs live under `install` and `cold` in `build/test/console/std` or `std-uefi`. Both configurations passed on QEMU with build 1842.
