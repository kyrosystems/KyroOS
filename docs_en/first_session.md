# From a clean checkout to a first program

## 1. Prepare Linux

Use an x86-64 system with GNU Make, GCC, GNU ld, NASM, Python 3, xorriso and QEMU x86-64 with SDL. Check `command -v make gcc ld nasm python3 xorriso qemu-system-x86_64`. The default kernel compiler is `x86_64-linux-gnu-gcc`. If your native x86-64 GCC is simply called gcc, add `TOOLCHAIN_PREFIX=` to the build.

The Bash, Mesa and text utility ports use the x86-64 GCC and G++ compilers, pkg-config, patch, tar, bzip2, gzip and xz. The first build downloads and checks pinned sources. To build offline, copy the populated source cache to the build host and point `KYRO_DISTFILES` at that directory. The default cache is `~/.cache/kyroos/distfiles`. See the recipes for [Bash](../ports/bash/README.md), [Mesa](../ports/mesa/README.md) and [text utilities](../ports/textutils/README.md) for the inputs.

```sh
git clone --branch dev https://github.com/kyrosystems/KyroOS.git
cd KyroOS
python3 tests/test_abi.py
python3 tools/kpm_repo.py
make -j4 all
make run
```

Skip cloning for an existing checkout. Check `git status -sb` before updating and preserve local work. Building changes the number in `src/include/version.h` and writes `etc/os-version`. The root directory receives `KyroOS-VERSION-BUILD.iso`. Running `make run` opens that image without compiling.

Without SDL, use `python3 tests/console_smoke.py --user user --iso FILE.iso`. The test boots a guest, types commands, captures screenshots and terminates its own VM. For an interactive session use `make run`. Its default configuration attaches no hard disk.

## 2. Log in and verify the image

Look for `SELFTEST_SUMMARY: 11/11` and `kyroos login:` on serial. Type `user` in the VM and press Enter. Live accounts have empty passwords. Use `root` for package and module changes. See [installed accounts](installer.md) for a disk image.

```sh
whoami
pwd
uname
ls /bin
posixcheck
bash /etc/shellcheck.sh demo
bash /etc/flowcheck.sh
ip6 show 1
gpuinfo
gears --gallium --check-gl
gears --check
gears
```

Expect `POSIXCHECK: PASS`, script output, `FLOW-CHECK-OK` and a Mesa GLU projection check. Watch the three gears rotate and press Q. Run `vkcube` and press Space to toggle fill mode. Esc returns to the console. If animation stalls, inspect [captures and logs](graphics_guide.md).

## 3. Try files and input

Use a fresh live root. Choose an unused directory when repeating. The `>` operator overwrites the destination.

```sh
mkdir /tmp/first
cd /tmp/first
echo "hello KyroOS" > message
echo "line two" >> message
cat message
cp message copy
mv copy renamed
ls
test -s renamed && echo ok
```

Expect `message` and `renamed` with two lines each. Ctrl+A and Ctrl+E move to the beginning and end of input. Ctrl+U clears the line and Ctrl+K deletes the suffix. Press Ctrl+B then C to create a tab. Use the prefix with N or P to switch. The corresponding commands are `win new`, `win next` and `win prev`.

## 4. Continue

- Try [the offline package](kpm.md) before external networking. Use root for changes.
- For GitHub installs see [the stable registry](registry.md).
- Build [four language examples](languages.md).
- Before attaching storage, read the [installer test](installer.md). Attach only a blank virtual disk.

Save important results outside the VM before shutdown. Run `poweroff` to stop the guest. The RAM root is volatile. Test screenshots remain on the host under `build/test/console`.
