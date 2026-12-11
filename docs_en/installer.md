# Installing and recovering KyroFS

**Installation overwrites the partition table and data.** Use a disposable VM with a new virtual IDE disk. Disconnect physical disks and shared folders. The [live image](build.md) is sufficient for exploration.

## Install in QEMU

1. Run `make all`. Choose an unused disk name in a separate directory. Creating an image over an existing file can destroy it.
2. Run the following commands at the project root using your ISO name. Keep the primary IDE attachment on subsequent boots.
3. Sign in as `root` on the live image. Run `installer --device /dev/sda`. Check the device and size before confirming erasure. Enter and repeat a password for `root`, then for `kyro` with UID 1000. See [account rules](security.md).
4. Wait for `installed successfully!` and run `poweroff`. On subsequent boots omit `-cdrom "$ISO" -boot d` from the QEMU command. Sign in as `kyro` using the password you chose.

```sh
ISO=KyroOS-26.11.14-1859.iso
test ! -e kyro-test.raw && qemu-img create -f raw kyro-test.raw 128M
# Continue only after successfully creating a fresh file.
qemu-system-x86_64 -machine pc -m 512M -serial stdio \
  -device virtio-rng-pci,disable-modern=on \
  -drive file=kyro-test.raw,format=raw,if=ide,index=0 -cdrom "$ISO" -boot d
```

The [installer](../userspace/installer/main.c) accepts a primary IDE disk from 48 MiB to 8 GiB with 512-byte sectors. It rejects installation from the installed system, RAM disks and unsupported targets. The `--yes` flag skips erasure confirmations. A separate `--test-accounts` option leaves both passwords empty for disposable tests only. Even this mode requires entropy for the volume ID.

## User name and home directory

To name the regular account `guest`, run `installer --device /dev/sda --user guest` in the live guest. The default is `kyro`. Use 1–31 ASCII letters, digits, underscores or hyphens. A leading hyphen and the names `root`, `users` and `wheel` are reserved. Both UID and GID remain 1000. The password prompt names the selected account.

On successful login, `init` creates a missing `/home/guest` with mode `0750` and assigns it to that account. Existing directories keep their owner and permissions. If the home is a file, owned by someone else or inaccessible to its owner, sign in as root and inspect the path before changing any permissions.

## What happens before the first write

After confirmation and account setup the installer reads the selected files into memory. It builds both Limine configuration copies, the FAT allocation chains, the directory entries and the KyroFS layout. It reports the number of used and available data clusters. Staging requires enough guest RAM to hold the boot payload alongside the live system. The target is opened for writing only after these checks. Its sector count and sector size are checked again.

| Limit | Effect |
| --- | --- |
| 72,000 boot sectors on disks up to 160,000 sectors, otherwise 131,072 | After reserved sectors and two FAT copies, 69,920 or 128,992 data clusters remain. Each cluster holds 512 bytes. Each file is rounded up separately. |
| 32 clusters per directory | Up to 512 entries, including one short entry and one entry per 13 long-name characters for each file. Subdirectories include `.` and `..`. The root includes the volume label. |
| Printable ASCII FAT names | Duplicate names ignoring case, reserved DOS device names, trailing spaces or dots and FAT-forbidden characters fail preflight. Literal 8.3 names are reserved before assigning numbered aliases. |
| 32 KiB Limine configuration buffer | An entry that does not fit stops the installation. |

If you see `FAT preflight failed. Disk untouched.`, check the previous diagnostic, the live image and free RAM. For a full directory shorten names or reduce the number of files. For insufficient cluster space reduce the payload or use a disk above the boot-partition threshold. After writing starts, a disk error or power failure may leave a partial installation. Keep backups. The installer reads back the complete MBR and Limine stage 2, then writes KyroFS and the FAT partition.

## Persistence and recovery

The first partition contains FAT32, Limine, the kernel and base files. The second holds two alternating KyroFS v3 checkpoints. The kernel checks the `/etc/kyro-root` marker against the partition geometry and volume ID. Look for `KyroFS: persistent root ready` on serial. Older installations without the marker remain volatile. There is no in-place format upgrade yet.

Changes to files, deletions, ownership, permissions, accounts and installed packages survive reboot. The `/tmp`, `/dev` and `/proc` trees remain volatile. Each checkpoint occupies up to 3/8 of partition two, capped at 64 MiB including metadata. Unmodified boot files reference the base image. Each mutation rewrites the state in the other bank and commits a generation number and CRC in the header last. Large writes can be slow. Leave space for KPM staging files.

If the latest copy is damaged, the kernel can recover the preceding generation and lose the latest change. If both copies fail, preserve the disk image before investigating. Avoid reinstalling over data. CRC cannot authenticate a disk.

## Host verification

After `make KEEP_BUILD=1 all`, run `python3 tests/test_installer_preflight.py --kvm`. Omit `--kvm` for software emulation. The test copies `build/isodir` and creates disposable 48 MiB IDE disks. It compares SHA-256 before and after each rejected installation, covering forbidden names, case collisions, directory overflow and insufficient data space. A successful installation checks both FATs, allocation chains, alias checksums, FSInfo and a cold login as `guest`. If installed, `fsck.fat -n` also examines a private copy of the boot partition.

`python3 tests/console_smoke.py --installer` creates a temporary 128 MiB disk, checks the MBR and boots without the ISO. Use `--persistence` to check passwords, permissions, files and a KPM package across cold starts. It corrupts the latest copy while the VM is off and verifies recovery. Actual power loss during a write needs separate testing.

Add `--kvm` when available. For UEFI supply matching `--uefi-code "$OVMF_CODE" --uefi-vars "$OVMF_VARS"`. Stage logs are under `build/test/console/std` or `std-uefi` with an extra `kvm` directory when enabled.
