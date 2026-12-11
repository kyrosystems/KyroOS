# POSIX interface coverage

This is a work list for porting software to KyroOS. A native syscall number describes the kernel ABI. POSIX specifies application interfaces and their behaviour. The [registry](syscalls.md) includes native services such as display control. The number of rows cannot measure POSIX conformance.

| Area | Available paths | Important limits or missing work |
|---|---|---|
| Process creation | `fork` with copy on write, `execve`, `waitpid` including stopped and continued children, `getpid`, `getppid`, `getpgid`, `setpgid`, `tcgetpgrp`, `tcsetpgrp` | One controlling console. Native spawn remains separate. |
| Arguments | `argv`, `environ`, `getenv`, `setenv`, `unsetenv`, `execv`, `execvp`, `execl`, `execlp`, `execle`, interpreter scripts | Up to 31 arguments and 32 environment entries. No dynamic linker. |
| Descriptors | `open`, `close`, `dup`, `dup2`, `fcntl`, close on exec, process-local `/dev/fd/N` | Only duplication, descriptor flags and reading file flags in fcntl. No record locks. |
| I/O | `read`, `write`, `lseek`, `pread`, `pwrite`, `readv`, `writev` | Positioned and vector paths target regular files. Up to 16 vectors and 1 MiB per vector call. |
| Namespace | `stat`, `fstat`, `access`, chmod/chown families, `rename`, `truncate`, `ftruncate`, `unlink` | Rename and resize target regular files on live and checkpointed KyroFS. Hard links and symbolic links are missing. |
| Directory streams | `opendir`, `fdopendir`, `readdir`, `closedir`, `dirfd`, `telldir`, `seekdir`, `rewinddir` | Native filesystems supply names and inode numbers. Ordered cookies are meaningful only on their originating stream. |
| Directory-relative operations | `openat`, `fstatat`, `mkdirat`, `unlinkat`, `renameat`, `faccessat`, `fchmodat`, `fchownat` | KyroFS supports regular-file rename. No directory rename, link, symlink, timestamp or execution variants. |
| Streams | `getline`, `getdelim`, `fileno`, `popen`, `pclose`, `system` | Native shell syntax and selected stream modes. Full stdio and signal semantics remain open. |
| Waiting | `pipe`, `poll`, `sched_yield` | Up to 16 poll descriptors, console input readiness and `TIOCGWINSZ`, simplified readiness for other devices, select via poll without urgent data, no signal-aware pselect or ppoll. |
| Time | `clock_gettime`, `clock_getres`, `nanosleep`, `time`, `gmtime_r`, `gmtime` | Monotonic time uses 100 Hz ticks. UTC realtime uses the RTC with second resolution. No high-resolution timers. |
| Memory | `brk`, `mmap`, `munmap`, `mprotect` | Anonymous private mappings in a bounded arena. No general shared or file-backed mappings. |
| Signals | `kill`, `sigaction`, `sigprocmask`, `sigsuspend`, asynchronous one-argument handlers | Four nested handlers per process. No real-time queue, alternate signal stacks or siginfo handlers. |
| Sockets | IPv4 TCP/UDP, IPv6 UDP on loopback and routed Ethernet, static routes, RA/SLAAC and forwarding, `inet_pton`, `inet_ntop`, `getpeername`, `getsockname`, selected `getsockopt` options | No IPv6 TCP endpoint, incomplete retransmission, shutdown and nonblocking semantics. |
| Identity | UID and GID operations, file ownership and mode checks | Simplified credential transitions, no full supplementary-group and set-ID model. |
| Additional libraries | Small native libc | Full pthreads, real-time IPC, locales, terminal modes, asynchronous I/O and many libc functions still require implementation and tests. |

## Working relative to a directory

Include `<kyroolib.h>`. Open an existing directory with `O_RDONLY | O_DIRECTORY`. Pass its descriptor to work below it without changing the current directory. Each path is limited to 255 bytes plus the terminator. An absolute path ignores the descriptor. Use `AT_FDCWD` for the calling thread’s current directory. A directory descriptor is a starting point for lookup. It does not confine a program to the subtree, since `..` can reach the parent.

```c
int dir = openat(AT_FDCWD, "/tmp", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
if (dir >= 0) {
    int fd = openat(dir, "example", O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd >= 0) {
        struct stat st;
        if (fstatat(dir, "example", &st, 0) == 0) {
            /* st.st_ino identifies the new file. */
        }
        close(fd);
        unlinkat(dir, "example", 0);
    }
    close(dir);
}
```

- Supply a mode when using `O_CREAT`. KyroFS applies the umask before saving a new file or directory. Existing regular-file descriptors keep their granted access after mode changes. Later opens check the current mode.
- `fstatat(fd, "", &st, AT_EMPTY_PATH)` describes a VFS descriptor. `O_NOFOLLOW` and `AT_SYMLINK_NOFOLLOW` are accepted where relevant. KyroFS has no symlink nodes.
- `faccessat` checks real user and group IDs by default. `AT_EACCESS` selects effective IDs. `fchmodat` permits the owner or root to update rwx bits. `fchownat` requires root and accepts `UINT32_MAX` to preserve either ID.
- `unlinkat` takes zero for a file and `AT_REMOVEDIR` for an empty directory. An open directory survives removal until its last descriptor closes. Creating entries in the removed directory fails with `ENOENT`.
- A missing descriptor yields `EBADF` for a relative path, a regular file used as a base yields `ENOTDIR` and a directory without search permission yields `EACCES`. The libc wrappers return `-1` and set `errno` on failure.

## Reading a directory

Include `<dirent.h>` to enumerate the entries supplied by a filesystem. Each stream owns its result buffer. Copy the name before reading the next entry from that stream. Use `errno` to distinguish a read error from the end of the directory.

```c
#include <dirent.h>
#include <errno.h>

int count_entries(const char *path) {
    DIR *dir = opendir(path);
    if (!dir) return -1;
    int count = 0;
    errno = 0;
    while (readdir(dir)) ++count;
    int read_error = errno;
    if (closedir(dir) < 0) return -1;
    if (read_error) {
        errno = read_error;
        return -1;
    }
    return count;
}
```

`opendir` sets close-on-exec. `fdopendir` takes ownership of a directory descriptor on success and preserves its close-on-exec setting. `dirfd` exposes the descriptor for calls such as `openat`. Use `telldir` and `seekdir` to save and restore a position on the same stream, or `rewinddir` to return to its start. Duplicates of a descriptor share the underlying position. Open the directory twice for independent scans. The filesystem determines entry order and whether it stores `.` and `..` explicitly.

Native programs including only `<kyroolib.h>` retain the indexed `readdir(fd, index, out)` interface. Code including both headers can use the explicit `kyro_readdir_at` name for indexed reads. Indexed reads leave the stream position unchanged.

## Reproduce

Run `python3 tests/test_abi.py` on the host and `posixcheck` in the guest. The latter is a regression suite for selected behaviours. See [the test source](../userspace/posixcheck/main.c) for the actual assertions and [console test](../tests/console_smoke.py) for cross-process checks. Neither test is a conformance suite.

## ABI compatibility

Slots 0–92 keep their old numbers. Slots 93–100 add directory-relative operations. Slot 62 (`SYS_EXECVE`) retains the legacy create-child behaviour, wrapped by `kyro_spawn`. New code calling libc `execve` uses slot 86 (`SYS_EXEC_IMAGE`) to replace the process image. Rebuild applications against the current header. A successful replacement never returns to its caller.
