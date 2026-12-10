#ifndef KYRO_POSIX_IO_H
#define KYRO_POSIX_IO_H
#include <stdint.h>

#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
struct timespec { int64_t tv_sec, tv_nsec; };

#define F_DUPFD 0
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_DUPFD_CLOEXEC 1030
#define FD_CLOEXEC 1
#define IOV_MAX 16
struct iovec { void *iov_base; unsigned long iov_len; };

#define AT_FDCWD (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR 0x200
#define AT_EACCESS 0x200
#define AT_EMPTY_PATH 0x1000

#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4

typedef unsigned long nfds_t;
struct pollfd { int fd; short events, revents; };
#define POLLIN   0x001
#define POLLOUT  0x004
#define POLLERR  0x008
#define POLLHUP  0x010
#define POLLNVAL 0x020
#endif
