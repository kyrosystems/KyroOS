# BusyBox text utilities

KyroOS installs BusyBox 1.37.0 as `/bin/awk`, `/bin/od`, `/bin/sed` and `/bin/tr`. Each file is the same static x86-64 executable. It selects a command by the basename of `argv[0]`. Separate entries work with the boot module loader and installer. GNU Bash remains the system Bash. The recipe checks the generated BusyBox table for exactly four commands.

| Guest command | Example |
| --- | --- |
| `tr` | `printf 'abcxyz' \| tr 'a-z' 'A-Z'` prints `ABCXYZ`. Supports deletion, squeeze, character classes and ranges. |
| `sed` | `printf 'one\ntwo\n' \| sed '1d'` prints `two`. Supports multiple commands, scripts, regular expressions, alternate delimiters and addressed blocks. |
| `od` | `printf '\001\002\177' \| od -t a` prints the address and the control byte names `soh stx del`. The shorthand `od -a` selects the same format. |
| `awk` | `printf 'red 3\nred 4\n' \| awk '$1=="red" {n+=$2} END {print n}'` prints `7`. |

For syntax in the guest, run a command with `--help`. These are the upstream BusyBox implementations. GNU-specific extensions and full POSIX utility conformance vary by command.

## Build and test

The standard ISO build includes the commands. From the repository root, `make -j4 textutils` builds the [native musl SDK](../mesa/README.md), links the multicall ELF into `build/ports/busybox-text` and stages the four names in `build/isodir/bin/`. Build tools include GNU Make, GCC, GNU binutils, Python 3, POSIX shell, sed, awk, tar and bzip2. Compiling BusyBox adds one source archive to the existing SDK inputs.

The port uses an unmodified [BusyBox release tarball](https://busybox.net/downloads/busybox-1.37.0.tar.bz2) with SHA-256 `3311dff32e746499f4df0d5df04d7eb396382d7e108bb9250e7b519b837043a4`. Every build verifies the archive in `KYRO_DISTFILES` (default `~/.cache/kyroos/distfiles`). The [upstream checksum](https://busybox.net/downloads/busybox-1.37.0.tar.bz2.sha256) and [build recipe](build.py) specify the inputs. The recipe enables the four applets, awk math, od format selection, tr classes and equivalence groups. It uses the SDK's libc and startup objects. A release carrying these binaries should make this archive, the musl source, the KyroOS adaptation and the build recipe for that revision available alongside the image. [Bundled notices](../../etc/textutils-licenses)

```sh
KYRO_BASH_OFFLINE=1 make -j4 textutils MESA_PREPARE_FLAGS=--offline TEXTUTILS_FLAGS=--offline
python3 ports/textutils/test-guest.py --kvm
```

The cache must already contain the BusyBox, [Bash](../bash/README.md) and Mesa inputs. For the guest test, first build a bootable image with `make all`. The test uses a temporary copy of its tree and disk, runs the utilities as an ordinary user and verifies actual output. Omit `--kvm` for QEMU software emulation.

The GNU Bash fixtures `braces.tests` (space-to-comma conversion), `case3.sub` (named bytes and awk fields), `arith-for.tests` (sed path removal), `heredoc1.sub` (sed first-line removal) and `posixexp5.sub` (od piped into an addressed sed block) use these commands. [GNU Bash upstream test runner](../../tests/test_bash_upstream.py)
