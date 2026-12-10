# Installing and recovering KyroFS

**Installation overwrites the partition table and data.** Use a disposable VM with a new virtual IDE disk. Disconnect physical disks and shared folders. The [live image](build.md) is sufficient for exploration.

## Install in QEMU

1. Run `make all`. Choose an unused disk name in a separate directory. Creating an image over an existing file can destroy it.
2. Run the following commands at the project root using your ISO name. Keep the primary IDE attachment on subsequent boots.
3. Sign in as `root` on the live image. Run `installer --device /dev/sda`. Check the device and size before confirming erasure. Enter and repeat a password for `root`, then for `kyro` with UID 1000. See [account rules](security.md).
4. Wait for `installed successfully!` and run `poweroff`. On subsequent boots omit `-cdrom "$ISO" -boot d` from the QEMU command. Sign in as `kyro` using the password you chose.

```sh
ISO=KyroOS-26.11.14-1853.iso
test ! -e kyro-test.raw && qemu-img create -f raw kyro-test.raw 128M
# Continue only after successfully creating a fresh file.
qemu-system-x86_64 -machine pc -m 512M -serial stdio \
  -device virtio-rng-pci,disable-modern=on \
  -drive file=kyro-test.raw,format=raw,if=ide,index=0 -cdrom "$ISO" -boot d
```

The [installer](../userspace/installer/main.c) accepts a primary IDE disk from 48 MiB to 8 GiB with 512-byte sectors. It rejects installation from the installed system, RAM disks and unsupported targets. The `--yes` flag skips erasure confirmations. A separate `--test-accounts` option leaves both passwords empty for disposable tests only. Even this mode requires entropy for the volume ID.

## Persistence and recovery

The first partition contains FAT32, Limine, the kernel and base files. The second holds two alternating KyroFS v3 checkpoints. The kernel checks the `/etc/kyro-root` marker against the partition geometry and volume ID. Look for `KyroFS: persistent root ready` on serial. Older installations without the marker remain volatile. There is no in-place format upgrade yet.

Changes to files, deletions, ownership, permissions, accounts and installed packages survive reboot. The `/tmp`, `/dev` and `/proc` trees remain volatile. Each checkpoint occupies up to 3/8 of partition two, capped at 64 MiB including metadata. Unmodified boot files reference the base image. Each mutation rewrites the state in the other bank and commits a generation number and CRC in the header last. Large writes can be slow. Leave space for KPM staging files.

If the latest copy is damaged, the kernel can recover the preceding generation and lose the latest change. If both copies fail, preserve the disk image before investigating. Avoid reinstalling over data. CRC cannot authenticate a disk.

## Host verification

`python3 tests/console_smoke.py --installer` creates a temporary 128 MiB disk, checks the MBR and boots without the ISO. Use `--persistence` to check passwords, permissions, files and a KPM package across cold starts. It corrupts the latest copy while the VM is off and verifies recovery. Actual power loss during a write needs separate testing.

Add `--kvm` when available. For UEFI supply matching `--uefi-code "$OVMF_CODE" --uefi-vars "$OVMF_VARS"`. Stage logs are under `build/test/console/std` or `std-uefi` with an extra `kvm` directory when enabled.
