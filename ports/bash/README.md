# GNU Bash for KyroOS

The normal image build stages GNU Bash 5.3 with upstream patch level 20 as `/bin/bash`. `/bin/sh` starts the KyroOS shell. Bash uses GNU Readline and a statically linked, private port of musl 1.2.5 for x86-64. Its ELF has no dynamic interpreter.

## Build and verify

Use x86-64 Linux, GCC, GNU Make, GNU binutils, Python 3, patch, tar and POSIX shell build tools. A first build needs HTTPS access for the GNU source archive, official patches and musl. Every file is checked against [sources.sha256](sources.sha256). The first build writes about 12 MiB of compressed sources in `~/.cache/kyroos/distfiles`. Set `KYRO_DISTFILES` to choose another source cache. The cache survives `make clean` and is shared with the Mesa build. Use `make -C userspace bash-port` to install the shell in an existing image tree, or `make all` for a new ISO.

```sh
python3 ports/bash/build.py
python3 ports/bash/build.py --offline
make all
python3 ports/bash/test-guest.py build/ports/bash --kvm
```

The build produces `build/ports/bash` and keeps the compiler log in `build/ports/bash-build.log`. To compile on a disconnected machine, copy the validated source cache and set `KYRO_BASH_OFFLINE=1` before running Make. To force a fresh compile without changing source files, move the cached `build/ports/bash.build` stamp outside the build tree. Supply `--jobs N` to bound concurrent compilation. Upstream configure and generated host programs run in a temporary directory, separate from the target ELF.

The GNU archive and all 20 official patches were checked against Chet Ramey's signing key with fingerprint `7C01 35FB 088A AF6C 66C6 50B9 BB58 69F0 64EA 74AB`. The two upstream archives, 20 patches and the files in this directory are the inputs for rebuilding the distributed binary. When distributing the binary, make the corresponding sources and build recipe for that revision available alongside it. The live image carries the GNU and musl notices in `/etc/bash-licenses`. [GNU Bash distributions](https://ftp.gnu.org/gnu/bash/) · [GNU patch series](https://ftp.gnu.org/gnu/bash/bash-5.3-patches/) · [musl releases](https://musl.libc.org/releases/)

## Runtime and coverage

The ELF entry point adapts the KyroOS argument and environment vectors to musl startup. musl's internal calls are translated to the native `int 0x80` ABI. File status, directory entries, file flags and signal structures are converted explicitly. The single-thread runtime uses a private thread pointer in each process address space. The native shell and other applications retain their own libc.

The guest tests use an isolated ISO tree and an ordinary user. They require NASM, xorriso and QEMU. Omit `--kvm` to use emulation. They check the Bash version, indexed and associative arrays, arithmetic, regular expressions, file redirection, directory globbing, pipelines, both directions of process substitution through /dev/fd, external commands, environment inheritance, child exit status and the existing KyroOS scripts. The upstream `casemod` and `posixpat` scripts run against the corresponding reference outputs in the source tarball. Run `python3 tests/test_bash_upstream.py --kvm` for more GNU suites, including quoting, case patterns, brace expansion and positional parameters. It applies the verified patch series to the reference outputs and compiles the GNU fixture programs for KyroOS. Use `--suite NAME` to investigate an individual case. The full GNU test suite needs additional host utilities and build-tree fixtures.

Typing `bash` at the login shell opens the interactive GNU prompt. The guest test checks the Readline keyboard echo, executes `type history` and exits back to `sh`. The configuration enables GNU job control, process substitution and Readline. Gettext catalogs are disabled. The guest test stops a foreground job with Ctrl-Z, resumes it with `bg`, verifies its state with `jobs`, returns it to the terminal with `fg` and interrupts it with Ctrl-C. A separate child sends SIGUSR1 to the shell and triggers a Bash trap. The native regression checks a blocked signal, handler return, process groups and stopped, continued and exit wait statuses.

The kernel supports a single controlling console and one-argument signal handlers for signals 1–31. Handler return restores kernel-saved user registers, the FPU state and the previous signal mask. The nesting limit is four active handlers per process. Real-time signals, alternate signal stacks, siginfo handlers, terminal modes, pseudo-terminals and interval timers remain outside this port. Native descriptor, path and exec argument limits also apply. Programs which require a full POSIX host need additional testing and kernel work.

## Network redirections

Bash opens a guest socket for `/dev/tcp/HOST/PORT` or `/dev/udp/HOST/PORT` in a redirection. The runtime translates the socket family and address to the KyroOS ABI. IPv4 supports TCP and UDP. The IPv6 stack supports UDP. Supply a numeric IPv6 address without brackets. musl reads host aliases from `/etc/hosts` and service names from `/etc/services`. For names outside the hosts file it uses the native IPv4 DNS resolver for A records.

The private guest test starts a loopback echo server, resolves a host alias and a named TCP service, checks a TCP line, exchanges one-byte UDP datagrams over both address families and checks the exit status of a TCP connection to the closed listener. These tests run without an external server.
