/* Private musl syscall backend for the single-threaded GNU Bash port. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/uio.h>
#include <sys/select.h>
#include <poll.h>
#include <limits.h>
#include "kyro_sysnum.h"

static long native(long nr, long a, long b, long c, long d, long e, long f)
{
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile ("int $0x80" : "+a"(nr) : "D"(a), "S"(b), "d"(c),
                      "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory", "cc");
    return nr;
}

/* IPv4 addresses in the native socket ABI are host-order integers. Ports
   and the sixteen IPv6 address bytes use network order in both ABIs. */
int kyro_musl_dns4(const char *name, unsigned char addr[4])
{
    long ip = native(SYS_DNS_RESOLVE,(long)name,0,0,0,0,0);
    if (ip <= 0) return 0;
    uint32_t network_ip = htonl((uint32_t)ip);
    memcpy(addr,&network_ip,sizeof(network_ip));
    return 1;
}

static long open_socket(long family, long type, long protocol)
{
    if (type & SOCK_NONBLOCK) return -EOPNOTSUPP;
    long kind = type & ~SOCK_CLOEXEC;
    if (kind != SOCK_STREAM && kind != SOCK_DGRAM) return -ESOCKTNOSUPPORT;
    long fd = native(SYS_SOCKET,family,kind,protocol,0,0,0);
    if (fd >= 0 && (type & SOCK_CLOEXEC)) {
        long rc = native(SYS_FCNTL,fd,F_SETFD,FD_CLOEXEC,0,0,0);
        if (rc < 0) {
            native(SYS_CLOSE,fd,0,0,0,0,0);
            return rc;
        }
    }
    return fd;
}

static long connect_socket(long fd, const struct sockaddr *addr, long len)
{
    if (!addr || len < (long)sizeof(addr->sa_family)) return -EINVAL;
    if (addr->sa_family == AF_INET) {
        struct sockaddr_in peer;
        if (len < (long)sizeof(peer)) return -EINVAL;
        memcpy(&peer,addr,sizeof(peer));
        peer.sin_addr.s_addr = ntohl(peer.sin_addr.s_addr);
        return native(SYS_CONNECT,fd,(long)&peer,sizeof(peer),0,0,0);
    }
    if (addr->sa_family != AF_INET6) return -EAFNOSUPPORT;
    if (len < (long)sizeof(struct sockaddr_in6)) return -EINVAL;
    return native(SYS_CONNECT,fd,(long)addr,sizeof(struct sockaddr_in6),0,0,0);
}

static long open_flags(long flags)
{
    /* KyroOS access modes start at 1. Ignore the redundant O_LARGEFILE. */
    return (flags & ~(O_ACCMODE | O_LARGEFILE)) | ((flags & O_ACCMODE) + 1);
}

struct kyro_stat { uint32_t size, mode, ino, uid, gid; };

static long file_stat(long nr, long fd, long path, struct stat *out, long flags)
{
    struct kyro_stat info;
    long result = nr == SYS_FSTAT ? native(nr, fd, (long)&info, 0, 0, 0, 0)
                    : native(nr, fd, path, (long)&info, flags, 0, 0);
    if (result < 0) return result;
    *out = (struct stat){ .st_size = info.size, .st_mode = info.mode,
                         .st_ino = info.ino, .st_uid = info.uid, .st_gid = info.gid,
                         .st_nlink = 1, .st_blksize = 4096, .st_blocks = (info.size+511ULL)/512 };
    return 0;
}

static long directory_entries(long fd, char *buf, long len)
{
    /* Only request an entry after reserving space for the longest name. */
    struct { char name[256]; uint32_t ino; } item;
    size_t used = 0;
    if (len < (long)sizeof(struct dirent)) return -EINVAL;
    while ((size_t)len-used >= sizeof(struct dirent)) {
        long rc = native(SYS_READDIR_NEXT, fd, (long)&item, 0, 0, 0, 0);
        if (rc <= 0) return used ? (long)used : rc;
        struct dirent *entry = (void *)(buf+used);
        size_t namesize = strlen(item.name)+1;
        size_t size = (offsetof(struct dirent, d_name)+namesize+7) & ~(size_t)7;
        entry->d_ino = item.ino;
        entry->d_off = native(SYS_LSEEK,fd,0,1,0,0,0);
        entry->d_reclen = size;
        entry->d_type = DT_UNKNOWN;
        memcpy(entry->d_name,item.name,namesize);
        used += size;
    }
    return used;
}

/* The native vector calls currently support VFS descriptors. Keep a single
   pipe write atomic up to KyroOS PIPE_BUF and report partial transfers. */
static long vector_io(int writing, long fd, const struct iovec *iov, long count)
{
    long rc = native(writing ? SYS_WRITEV : SYS_READV, fd, (long)iov, count, 0, 0, 0);
    if (rc != -EOPNOTSUPP) return rc;
    char data[4096];
    size_t size = 0;
    for (long i = 0; i < count && size < sizeof(data); i++) {
        size_t n = iov[i].iov_len;
        if (n > sizeof(data)-size) n = sizeof(data)-size;
        if (writing && n) memcpy(data+size,iov[i].iov_base,n);
        size += n;
    }
    rc = native(writing ? SYS_WRITE : SYS_READ,fd,(long)data,size,0,0,0);
    if (!writing && rc > 0) {
        size_t done = 0;
        for (long i = 0; i < count && done < (size_t)rc; i++) {
            size_t n = iov[i].iov_len;
            if (n > (size_t)rc-done) n = (size_t)rc-done;
            if (n) memcpy(iov[i].iov_base,data+done,n);
            done += n;
        }
    }
    return rc;
}

/* Readline uses select to multiplex the terminal and timeout. The kernel
   exposes poll and at most 16 open descriptors per process. */
static long select_fds(long nfds, fd_set *rd, fd_set *wr, fd_set *ex, struct timeval *tv)
{
    struct pollfd watched[16];
    if (nfds < 0 || nfds > FD_SETSIZE) return -EINVAL;
    int n = 0;
    for (int fd = 0; fd < nfds; fd++) {
        short events = (rd && FD_ISSET(fd,rd) ? POLLIN : 0) |
                       (wr && FD_ISSET(fd,wr) ? POLLOUT : 0) |
                       (ex && FD_ISSET(fd,ex) ? POLLPRI : 0);
        if (!events) continue;
        if (fd >= 16) return -EBADF;
        watched[n++] = (struct pollfd){.fd=fd,.events=events};
    }
    int timeout = -1;
    if (tv) {
        if (tv->tv_sec < 0 || tv->tv_usec < 0 || tv->tv_usec >= 1000000) return -EINVAL;
        if (tv->tv_sec > (INT_MAX-1000)/1000) return -EOVERFLOW;
        timeout = tv->tv_sec*1000 + (tv->tv_usec+999)/1000;
    }
    long rc = native(SYS_POLL,(long)watched,n,timeout,0,0,0);
    if (rc < 0) return rc;
    for (int i = 0; i < n; i++) if (watched[i].revents & POLLNVAL) return -EBADF;
    if (rd) FD_ZERO(rd);
    if (wr) FD_ZERO(wr);
    if (ex) FD_ZERO(ex);
    int ready = 0;
    for (int i = 0; i < n; i++) {
        short mask = watched[i].revents;
        if ((watched[i].events & POLLIN) && (mask & (POLLIN|POLLERR|POLLHUP))) {
            FD_SET(watched[i].fd,rd);
            ready++;
        }
        if ((watched[i].events & POLLOUT) && (mask & (POLLOUT|POLLERR))) {
            FD_SET(watched[i].fd,wr);
            ready++;
        }
        if ((watched[i].events & POLLPRI) && (mask & POLLPRI)) {
            FD_SET(watched[i].fd,ex);
            ready++;
        }
    }
    return ready;
}

long kyro_musl_call(long n, long a, long b, long c, long d, long e, long f)
{
    long nr;
    switch (n) {
    case SYS_exit_group: nr = SYS_EXIT; break;
    case SYS_exit: nr = SYS_EXIT; break;
    case SYS_read: nr = SYS_READ; break;
    case SYS_write: nr = SYS_WRITE; break;
    case SYS_readv: case SYS_writev:
        return vector_io(n == SYS_writev,a,(void *)b,c);
    case SYS_close: nr = SYS_CLOSE; break;
    case SYS_ftruncate: nr = SYS_FTRUNCATE; break;
    case SYS_truncate: nr = SYS_TRUNCATE; break;
    case SYS_pread64: nr = SYS_PREAD; break;
    case SYS_pwrite64: nr = SYS_PWRITE; break;
    case SYS_lseek: nr = SYS_LSEEK; break;
    case SYS_chdir: nr = SYS_CHDIR; break;
    case SYS_getpid: nr = SYS_GETPID; break;
    case SYS_gettid: nr = SYS_GETPID; break;
    case SYS_getppid: nr = SYS_GETPPID; break;
    case SYS_getuid: nr = SYS_GETUID; break;
    case SYS_getgid: nr = SYS_GETGID; break;
    case SYS_geteuid: nr = SYS_GETEUID; break;
    case SYS_getegid: nr = SYS_GETEGID; break;
    case SYS_umask: nr = SYS_UMASK; break;
    case SYS_chmod: nr = SYS_CHMOD; break;
    case SYS_fchmod: nr = SYS_FCHMOD; break;
    case SYS_chown: nr = SYS_CHOWN; break;
    case SYS_fchown: nr = SYS_FCHOWN; break;
    case SYS_setuid: nr = SYS_SETUID; break;
    case SYS_setgid: nr = SYS_SETGID; break;
    case SYS_access: nr = SYS_ACCESS; break;
    case SYS_faccessat: return native(SYS_FACCESSAT,a,b,c,0,0,0);
    case SYS_faccessat2: nr = SYS_FACCESSAT; break;
    case SYS_unlink: nr = SYS_UNLINK; break;
    case SYS_unlinkat: nr = SYS_UNLINKAT; break;
    case SYS_rmdir: nr = SYS_RMDIR; break;
    case SYS_rename: nr = SYS_RENAME; break;
    case SYS_renameat: nr = SYS_RENAMEAT; break;
    case SYS_mkdirat: nr = SYS_MKDIRAT; break;
    case SYS_dup: nr = SYS_DUP; break;
    case SYS_dup2: nr = SYS_DUP2; break;
    case SYS_pipe: nr = SYS_PIPE; break;
    case SYS_fork: nr = SYS_FORK; break;
    case SYS_execve: nr = SYS_EXEC_IMAGE; break;
    case SYS_wait4: nr = SYS_WAITPID; break;
    case SYS_getpgrp: return native(SYS_GETPGID,0,0,0,0,0,0);
    case SYS_getpgid: nr = SYS_GETPGID; break;
    case SYS_setpgid: nr = SYS_SETPGID; break;
    case SYS_rt_sigsuspend: return native(SYS_SIGSUSPEND,*(uint64_t *)a << 1,0,0,0,0,0);
    case SYS_kill: nr = SYS_KILL; break;
    case SYS_poll: nr = SYS_POLL; break;
    case SYS_mmap: nr = SYS_MMAP; break;
    case SYS_munmap: nr = SYS_MUNMAP; break;
    case SYS_mprotect: nr = SYS_MPROTECT; break;
    case SYS_sched_yield: nr = SYS_SCHED_YIELD; break;
    case SYS_nanosleep: nr = SYS_NANOSLEEP; break;
    case SYS_clock_gettime: nr = SYS_CLOCK_GETTIME; break;
    case SYS_clock_getres: nr = SYS_CLOCK_GETRES; break;
    case SYS_open:
        return native(SYS_OPENAT, AT_FDCWD, a, open_flags(b), c, 0, 0);
    case SYS_openat:
        return native(SYS_OPENAT, a, b, open_flags(c), d, 0, 0);
    case SYS_mkdir:
        return native(SYS_MKDIRAT, AT_FDCWD, a, b, 0, 0, 0);
    case SYS_stat: case SYS_lstat:
        return file_stat(SYS_FSTATAT, AT_FDCWD, a, (void *)b,
                         n == SYS_lstat ? AT_SYMLINK_NOFOLLOW : 0);
    case SYS_newfstatat:
        return file_stat(SYS_FSTATAT, a, b, (void *)c, d);
    case SYS_fstat:
        return file_stat(SYS_FSTAT, a, 0, (void *)b, 0);
    case SYS_getdents64:
        return directory_entries(a, (void *)b, c);
    case SYS_fcntl: {
        long rc = native(SYS_FCNTL,a,b,c,0,0,0);
        if (b == F_GETFL && rc >= 0)
            rc = (rc & ~3UL) | ((rc & 3)-1);
        return rc;
    }
    case SYS_getcwd: {
        long rc = native(SYS_GETCWD,a,b,0,0,0,0);
        return rc < 0 ? rc : (long)strlen((char *)a)+1;
    }
    case SYS_set_tid_address:
        return native(SYS_GETPID,0,0,0,0,0,0);
    case SYS_ioctl:
        if (b == TIOCGWINSZ || b == TIOCGPGRP || b == TIOCSPGRP) return native(SYS_IOCTL,a,b,c,0,0,0);
        return -ENOTTY;
    case SYS_prlimit64:
        if ((a && a != native(SYS_GETPID,0,0,0,0,0,0)) || c || !d || b != RLIMIT_NOFILE)
            return -ENOSYS;
        *(struct rlimit *)d = (struct rlimit){16,16};
        return 0;
    case SYS_rt_sigprocmask: {
        uint32_t old = 0;
        uint32_t mask = b ? *(const uint64_t *)b << 1 : 0;
        long rc = native(SYS_SIGPROCMASK,a,b ? (long)&mask : 0,(long)&old,0,0,0);
        if (!rc && c) *(uint64_t *)c = old >> 1;
        return rc;
    }
    case SYS_rt_sigaction: {
        struct kernel_action { long handler, flags, restorer; uint64_t mask; };
        struct kyro_action { long handler; uint32_t mask, flags; } in, out;
        struct kernel_action *act = (void *)b, *old = (void *)c;
        if (act) in = (struct kyro_action){act->handler,act->mask << 1,act->flags & ~0x04000000UL /* Linux SA_RESTORER */};
        long rc = native(SYS_SIGACTION,a,act ? (long)&in : 0,old ? (long)&out : 0,0,0,0);
        if (!rc && old) *old = (struct kernel_action){.handler=out.handler,.flags=out.flags,.mask=out.mask >> 1};
        return rc;
    }
    case SYS_socket:
        return open_socket(a,b,c);
    case SYS_connect:
        return connect_socket(a,(void *)b,c);
    case SYS_select:
        return select_fds(a,(void *)b,(void *)c,(void *)d,(void *)e);
    case SYS_brk:
        return 0; /* musl's allocator falls back to native anonymous mappings */
    case SYS_uname: {
        struct utsname *u = (void *)a;
        *u = (struct utsname){.sysname="KyroOS", .machine="x86_64"};
        return native(SYS_GETHOSTNAME,(long)u->nodename,sizeof u->nodename,0,0,0,0);
    }
    default:
        return -ENOSYS;
    }
    return native(nr,a,b,c,d,e,f);
}
