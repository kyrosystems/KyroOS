# POSIX interface coverage

This is a work list for porting software to KyroOS. A native syscall number describes the kernel ABI. POSIX specifies application interfaces and their behaviour. The [registry](syscalls.md) includes native services such as display control. The number of rows cannot measure POSIX conformance.

| Area | Available paths | Important limits or missing work |
|---|---|---|
| Process creation | `fork` with copy on write, `execve`, `waitpid`, `getpid`, `getppid` | No complete job control, process groups or stopped-child reports. Native spawn remains separate. |
| Arguments | `argv`, `environ`, `getenv`, `setenv`, `unsetenv`, `execv`, `execvp`, `execl`, `execlp`, `execle`, interpreter scripts | Up to 31 arguments and 32 environment entries. No dynamic linker. |
| Descriptors | `open`, `close`, `dup`, `dup2`, `fcntl`, close on exec | Only duplication, descriptor flags and reading file flags in fcntl. No record locks. |
| I/O | `read`, `write`, `lseek`, `pread`, `pwrite`, `readv`, `writev` | Positioned and vector paths target regular files. Up to 16 vectors and 1 MiB per vector call. |
| Namespace | `stat`, `fstat`, `access`, chmod/chown families, `rename`, `truncate`, `ftruncate`, `unlink` | Rename and resize target regular files on live and checkpointed KyroFS. No general *at family or complete hard-link and symlink semantics. |
| Streams | `getline`, `getdelim`, `fileno`, `popen`, `pclose`, `system` | Native shell syntax and selected stream modes. Full stdio and signal semantics remain open. |
| Waiting | `pipe`, `poll`, `sched_yield` | Up to 16 poll descriptors, simplified device readiness, select via poll without urgent data, no signal-aware pselect or ppoll. |
| Time | `clock_gettime`, `clock_getres`, `nanosleep` | Monotonic time uses 100 Hz ticks. UTC realtime uses the RTC with second resolution. No high-resolution timers. |
| Memory | `brk`, `mmap`, `munmap`, `mprotect` | Anonymous private mappings in a bounded arena. No general shared or file-backed mappings. |
| Signals | `kill`, `sigaction`, `sigprocmask` | Incomplete delivery, masking and restart semantics. |
| Sockets | IPv4 TCP/UDP, IPv6 UDP loopback, `inet_pton`, `inet_ntop`, `getpeername`, `getsockname`, selected `getsockopt` options | No external IPv6 or IPv6 TCP, incomplete retransmission, shutdown and nonblocking semantics. |
| Identity | UID and GID operations, file ownership and mode checks | Simplified credential transitions, no full supplementary-group and set-ID model. |
| Additional libraries | Small native libc | Full pthreads, real-time IPC, locales, terminal job control, asynchronous I/O and many libc functions still require implementation and tests. |

## Reproduce

Run `python3 tests/test_abi.py` on the host and `posixcheck` in the guest. The latter is a regression suite for selected behaviours. See [the test source](../userspace/posixcheck/main.c) for the actual assertions and [console test](../tests/console_smoke.py) for cross-process checks. Neither test is a conformance suite.

## ABI compatibility

Slots 0–74 keep their old numbers. Slot 62 (`SYS_EXECVE`) retains the legacy create-child behaviour, wrapped by `kyro_spawn`. New code calling libc `execve` uses slot 86 (`SYS_EXEC_IMAGE`) to replace the process image. Rebuild applications against the current header. A successful replacement never returns to its caller.
