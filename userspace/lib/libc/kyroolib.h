#ifndef KYROLIB_H
#define KYROLIB_H

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h> // For va_list, va_start, va_arg, va_end
#include <stdbool.h> // For bool type in sprintf

#include "vfs.h" // For O_* flags (e.g. O_RDONLY)
#include "event.h" // For event_t
#include "sysnum.h"
#include "procinfo.h" // shared kernel/userspace introspection structs
#include "socket.h" // For sockaddr_in
#include "signal.h"
#include "tty_io.h"

// Standard open flags (simplified)
#define O_RDONLY    0x0001 // Open for reading only
#define O_WRONLY    0x0002 // Open for writing only
#define O_RDWR      0x0003 // Open for reading and writing
#define O_CREAT     0x0040 // Create file if it does not exist
#define O_TRUNC     0x0200 // Truncate size to 0
#define O_APPEND    0x0400 // Append mode

#define SYS_SENDTO    28
#define SYS_RECVFROM  29

uint32_t dns_resolve(const char *host);

static inline uint64_t _syscall6(uint64_t num, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5,
                                uint64_t a6) {
  /* Pin every argument to its ABI register up front. Plain "r" inputs with
   * movq chains let the allocator pick rdi/rsi/rdx/rax for later operands
   * and earlier movqs then clobber them (classic wrapper bug). */
  register uint64_t r_num __asm__("rax") = num;
  register uint64_t r_a1  __asm__("rdi") = a1;
  register uint64_t r_a2  __asm__("rsi") = a2;
  register uint64_t r_a3  __asm__("rdx") = a3;
  register uint64_t r_a4  __asm__("r10") = a4;
  register uint64_t r_a5  __asm__("r8")  = a5;
  register uint64_t r_a6  __asm__("r9")  = a6;
  __asm__ __volatile__("int $0x80"
                       : "+a"(r_num)
                       : "r"(r_a1), "r"(r_a2), "r"(r_a3),
                         "r"(r_a4), "r"(r_a5), "r"(r_a6)
                       : "memory", "rcx", "r11");
  return r_num;
}

/* POSIX-style wrapper: kernel returns -errno; sets errno, returns -1. */
#include <errno.h>
void __set_errno(int err_code);
static inline long _sys(long num, long a1, long a2, long a3,
                        long a4, long a5, long a6) {
  long r = (long)_syscall6((uint64_t)num, (uint64_t)a1, (uint64_t)a2,
                           (uint64_t)a3, (uint64_t)a4, (uint64_t)a5, (uint64_t)a6);
  if (r < 0 && r >= -133) { __set_errno((int)-r); return -1; }
  return r;
}

static inline uint64_t syscall(uint64_t num, uint64_t a1, uint64_t a2,
                               uint64_t a3) {
  return (uint64_t)_sys((long)num, (long)a1, (long)a2, (long)a3, 0, 0, 0);
}

#include "posix_io.h"

static inline int fcntl(int fd, int cmd, ...) {
  int arg = 0;
  if (cmd == F_SETFD || cmd == F_DUPFD || cmd == F_DUPFD_CLOEXEC) {
    va_list ap;
    va_start(ap,cmd);
    arg = va_arg(ap,int);
    va_end(ap);
  }
  return syscall(SYS_FCNTL,fd,cmd,arg);
}
static inline int rename(const char *from, const char *to) {
  return syscall(SYS_RENAME,(uintptr_t)from,(uintptr_t)to,0);
}
static inline int truncate(const char *path, long length) {
  return syscall(SYS_TRUNCATE,(uintptr_t)path,length,0);
}
static inline int ftruncate(int fd, long length) {
  return syscall(SYS_FTRUNCATE,fd,length,0);
}
static inline long readv(int fd, const struct iovec *iov, int count) {
  return syscall(SYS_READV,fd,(uintptr_t)iov,count);
}
static inline long writev(int fd, const struct iovec *iov, int count) {
  return syscall(SYS_WRITEV,fd,(uintptr_t)iov,count);
}
static inline int getppid(void) { return syscall(SYS_GETPPID, 0, 0, 0); }
static inline int sched_yield(void) { return syscall(SYS_SCHED_YIELD, 0, 0, 0); }
static inline int access(const char *path, int mode) {
  return syscall(SYS_ACCESS, (uintptr_t)path, mode, 0);
}
static inline int clock_gettime(int id, struct timespec *out) {
  return syscall(SYS_CLOCK_GETTIME, id, (uintptr_t)out, 0);
}
static inline int clock_getres(int id, struct timespec *out) {
  return syscall(SYS_CLOCK_GETRES, id, (uintptr_t)out, 0);
}
static inline int nanosleep(const struct timespec *req, struct timespec *rem) {
  return syscall(SYS_NANOSLEEP, (uintptr_t)req, (uintptr_t)rem, 0);
}
static inline int poll(struct pollfd *fds, nfds_t n, int timeout) {
  return syscall(SYS_POLL, (uintptr_t)fds, n, timeout);
}
static inline int getpeername(int fd, void *addr, socklen_t *len) {
  return syscall(SYS_GETPEERNAME, fd, (uintptr_t)addr, (uintptr_t)len);
}
static inline int getsockopt(int fd, int level, int opt, void *val, socklen_t *len) {
  return _sys(SYS_GETSOCKOPT, fd, level, opt, (long)val, (long)len, 0);
}
static inline long pread(int fd, void *buf, size_t count, long offset) {
  return _sys(SYS_PREAD, fd, (long)buf, count, offset, 0, 0);
}
static inline long pwrite(int fd, const void *buf, size_t count, long offset) {
  return _sys(SYS_PWRITE, fd, (long)buf, count, offset, 0, 0);
}

void print(const char *str);
void print_flush(void);
static inline void exit(int status) {
  print_flush();
  syscall(SYS_EXIT, (uint64_t)status, 0, 0);
}
void print_u32(uint32_t n);
void print_u64(uint64_t n);
void print_hex(uint32_t n);

static inline int _kyro_vsnprintf(char *buffer, size_t size, const char *format, va_list args) {
  size_t total = 0;
  size_t limit = (size > 0 && buffer) ? (size - 1) : 0;

#define KYRO_EMIT(ch)                                                          \
  do {                                                                         \
    if (total < limit) {                                                       \
      buffer[total] = (ch);                                                    \
    }                                                                          \
    total++;                                                                   \
  } while (0)

  if (!format) {
    if (size > 0 && buffer) buffer[0] = '\0';
    return 0;
  }

  while (*format) {
    if (*format == '%') {
      format++;
      if (!*format) {
        KYRO_EMIT('%');
        break;
      }
      if (*format == '%') {
        KYRO_EMIT('%');
        format++;
        continue;
      }

      bool left_align = false;
      if (*format == '-') {
        left_align = true;
        format++;
      }

      int padding = 0;
      char pad_char = ' ';
      if (*format == '0' && !left_align) {
        pad_char = '0';
        format++;
      }

      while (*format >= '0' && *format <= '9') {
        padding = padding * 10 + (*format - '0');
        format++;
      }

      bool is_long = false;
      bool is_long_long = false;
      if (*format == 'l') {
        is_long = true;
        format++;
        if (*format == 'l') {
          is_long_long = true;
          format++;
        }
      }

      if (!*format) {
        KYRO_EMIT('%');
        break;
      }

      switch (*format) {
      case 's': {
        char *s = va_arg(args, char *);
        if (!s)
          s = "(null)";
        int slen = 0;
        while (s[slen]) slen++;
        if (!left_align && padding > slen) {
          for (int p = 0; p < padding - slen; p++) KYRO_EMIT(' ');
        }
        for (int p = 0; p < slen; p++) KYRO_EMIT(s[p]);
        if (left_align && padding > slen) {
          for (int p = 0; p < padding - slen; p++) KYRO_EMIT(' ');
        }
        break;
      }
      case 'c': {
        char c = (char)va_arg(args, int);
        KYRO_EMIT(c);
        break;
      }
      case 'p':
      case 'x': {
        uint64_t val;
        if (*format == 'p') {
          val = (uint64_t)va_arg(args, void *);
          KYRO_EMIT('0');
          KYRO_EMIT('x');
        } else {
          if (is_long_long || is_long) {
            val = va_arg(args, uint64_t);
          } else {
            val = (uint64_t)va_arg(args, uint32_t);
          }
        }

        char hex_chars[] = "0123456789abcdef";
        char hex_buf[20];
        int i = 0;
        if (val == 0) {
          hex_buf[i++] = '0';
        } else {
          while (val > 0) {
            hex_buf[i++] = hex_chars[val % 16];
            val /= 16;
          }
        }

        int orig_i = i;
        int h_padding = padding > orig_i ? padding : orig_i;
        if (!left_align) {
          for (int j = 0; j < h_padding - orig_i; j++) {
            KYRO_EMIT(pad_char);
          }
        }
        while (i > 0) {
          KYRO_EMIT(hex_buf[--i]);
        }
        if (left_align) {
          for (int j = 0; j < h_padding - orig_i; j++) {
            KYRO_EMIT(' ');
          }
        }
        break;
      }
      case 'u':
      case 'd': {
        uint64_t val;
        bool is_negative = false;
        if (*format == 'd') {
          int64_t sval;
          if (is_long_long || is_long) {
            sval = va_arg(args, int64_t);
          } else {
            sval = (int64_t)va_arg(args, int);
          }
          if (sval < 0) {
            is_negative = true;
            val = (uint64_t)0 - (uint64_t)sval;
          } else {
            val = (uint64_t)sval;
          }
        } else {
          if (is_long_long || is_long) {
            val = va_arg(args, uint64_t);
          } else {
            val = (uint64_t)va_arg(args, uint32_t);
          }
        }

        char num_str[21];
        int i = 0;
        if (val == 0) {
          num_str[i++] = '0';
        } else {
          while (val > 0) {
            num_str[i++] = (val % 10) + '0';
            val /= 10;
          }
        }

        int total_len = i + (is_negative ? 1 : 0);
        int pad_len = (padding > total_len) ? (padding - total_len) : 0;

        if (!left_align) {
          if (pad_char == '0') {
            if (is_negative) KYRO_EMIT('-');
            for (int j = 0; j < pad_len; j++) KYRO_EMIT('0');
          } else {
            for (int j = 0; j < pad_len; j++) KYRO_EMIT(' ');
            if (is_negative) KYRO_EMIT('-');
          }
        } else {
          if (is_negative) KYRO_EMIT('-');
        }

        while (i > 0) {
          KYRO_EMIT(num_str[--i]);
        }

        if (left_align) {
          for (int j = 0; j < pad_len; j++) KYRO_EMIT(' ');
        }
        break;
      }
      default:
        KYRO_EMIT('%');
        KYRO_EMIT(*format);
        break;
      }
    } else {
      KYRO_EMIT(*format);
    }
    format++;
  }

#undef KYRO_EMIT

  if (size > 0 && buffer) {
    size_t nul = (total < limit) ? total : limit;
    buffer[nul] = '\0';
  }
  return (int)total;
}

int vsnprintf(char *str, size_t size, const char *format, va_list ap);

static inline int vsprintf(char *buffer, const char *format, va_list args) {
  return _kyro_vsnprintf(buffer, (size_t)-1, format, args);
}

static inline int sprintf(char *buffer, const char *format, ...) {
  va_list args;
  va_start(args, format);
  int ret = _kyro_vsnprintf(buffer, (size_t)-1, format, args);
  va_end(args);
  return ret;
}

static inline int snprintf(char *buffer, size_t size, const char *format, ...) {
  va_list args;
  va_start(args, format);
  int ret = _kyro_vsnprintf(buffer, size, format, args);
  va_end(args);
  return ret;
}

static inline int printf(const char *format, ...) {
  char buf[1024];
  va_list args;
  va_start(args, format);
  int ret = _kyro_vsnprintf(buf, sizeof(buf), format, args);
  va_end(args);
  print(buf);
  print_flush();
  return ret;
}

int puts(const char *s);

static inline int open(const char *path, int flags) {
  return (int)syscall(SYS_OPEN, (uint64_t)path, (uint64_t)flags, 0);
}
static inline int openat(int dirfd, const char *path, int flags, ...) {
  int mode = 0;
  if (flags & O_CREAT) {
    va_list ap;
    va_start(ap, flags);
    mode = va_arg(ap, int);
    va_end(ap);
  }
  return (int)_sys(SYS_OPENAT, dirfd, (long)path, flags, mode, 0, 0);
}
static inline int fstatat(int dirfd, const char *path, struct stat *st, int flags) {
  return (int)_sys(SYS_FSTATAT, dirfd, (long)path, (long)st, flags, 0, 0);
}
static inline int mkdirat(int dirfd, const char *path, uint32_t mode) {
  return (int)_sys(SYS_MKDIRAT, dirfd, (long)path, mode, 0, 0, 0);
}
static inline int unlinkat(int dirfd, const char *path, int flags) {
  return (int)_sys(SYS_UNLINKAT, dirfd, (long)path, flags, 0, 0, 0);
}
static inline int renameat(int srcfd, const char *from, int dstfd, const char *to) {
  return (int)_sys(SYS_RENAMEAT, srcfd, (long)from, dstfd, (long)to, 0, 0);
}
static inline int faccessat(int dirfd, const char *path, int mode, int flags) {
  return (int)_sys(SYS_FACCESSAT, dirfd, (long)path, mode, flags, 0, 0);
}
static inline int fchmodat(int dirfd, const char *path, uint32_t mode, int flags) {
  return (int)_sys(SYS_FCHMODAT, dirfd, (long)path, mode, flags, 0, 0);
}
static inline int fchownat(int dirfd, const char *path, uint32_t uid, uint32_t gid, int flags) {
  return (int)_sys(SYS_FCHOWNAT, dirfd, (long)path, uid, gid, flags, 0);
}
static inline int close(int fd) {
  return (int)syscall(SYS_CLOSE, (uint64_t)fd, 0, 0);
}
static inline int read(int fd, void *buf, size_t size) {
  print_flush(); /* console prompts must be visible before blocking on input */
  return (int)syscall(SYS_READ, (uint64_t)fd, (uint64_t)buf, (uint64_t)size);
}

static inline int write(int fd, const void *buf, size_t size) {
  return (int)syscall(SYS_WRITE, (uint64_t)fd, (uint64_t)buf, (uint64_t)size);
}
static inline int mkdir(const char *path) {
  return (int)syscall(SYS_MKDIR, (uint64_t)path, 0, 0);
}
static inline int stat(const char *path, struct stat *stat_buf) {
  return (int)syscall(SYS_STAT, (uint64_t)path, (uint64_t)stat_buf, 0);
}
static inline int unlink(const char *path) {
  return (int)syscall(SYS_UNLINK, (uint64_t)path, 0, 0);
}
static inline int rmdir(const char *path) {
  return (int)syscall(SYS_RMDIR, (uint64_t)path, 0, 0);
}
/* Historical indexed form used by programs including only kyroolib.h. */
#ifndef KYRO_DIRENT_H
#define readdir kyro_readdir_at
#endif
static inline int kyro_readdir_at(int fd, int index, struct dirent *dir_entry) {
  return (int)syscall(SYS_READDIR, (uint64_t)fd, (uint64_t)index, (uint64_t)dir_entry);
}
static inline int create(const char *path) {
    return open(path, O_CREAT | O_TRUNC | O_WRONLY);
}
static inline int exec(const char *path, char **argv, int argc) {
    return (int)syscall(SYS_EXEC, (uint64_t)path, (uint64_t)argv, (uint64_t)argc);
}

// New socket wrappers
static inline int socket(int domain, int type, int protocol) {
  return (int)syscall(SYS_SOCKET, (uint64_t)domain, (uint64_t)type, (uint64_t)protocol);
}
static inline int bind(int sockfd, const void *addr, size_t addrlen) {
  return (int)syscall(SYS_BIND, (uint64_t)sockfd, (uint64_t)addr, (uint64_t)addrlen);
}
static inline int listen(int sockfd, int backlog) {
  return (int)syscall(SYS_LISTEN, (uint64_t)sockfd, (uint64_t)backlog, 0);
}
static inline int accept(int sockfd, struct sockaddr_in *addr, size_t *addrlen) {
  return (int)syscall(SYS_ACCEPT, (uint64_t)sockfd, (uint64_t)addr, (uint64_t)addrlen);
}
static inline int connect(int sockfd, const void *addr, size_t addrlen) {
  return (int)syscall(SYS_CONNECT, (uint64_t)sockfd, (uint64_t)addr, (uint64_t)addrlen);
}

// Host to network byte order conversion for 16-bit unsigned short
static inline uint16_t htons(uint16_t val) {
    return (val << 8) | (val >> 8);
}
static inline int send(int sockfd, const void *buf, size_t len, int /*flags*/) {
    return syscall(SYS_SEND, sockfd, (uint64_t)buf, len);
}
static inline int recv(int sockfd, void *buf, size_t len, int /*flags*/) {
    return syscall(SYS_RECV, sockfd, (uint64_t)buf, len);
}

static inline int sendto(int sockfd, const void *buf, size_t len, int flags,
                         const void *addr, socklen_t addrlen) {
    return (int)_sys(SYS_SENDTO, sockfd, (long)buf, len, flags, (long)addr, addrlen);
}

static inline int recvfrom(int sockfd, void *buf, size_t len, int flags,
                            void *addr, socklen_t *addrlen) {
    return (int)_sys(SYS_RECVFROM, sockfd, (long)buf, len, flags, (long)addr, (long)addrlen);
}

static inline int setsockopt(int sockfd, int level, int optname,
                              const void *optval, socklen_t optlen) {
    return (int)_sys(SYS_SETSOCKOPT, sockfd, level, optname, (long)optval, optlen, 0);
}


static inline int sha256(const uint8_t* data, size_t len, uint8_t* hash_out) {
  return (int)syscall(SYS_SHA256, (uint64_t)data, (uint64_t)len, (uint64_t)hash_out);
}

static inline int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return (unsigned char)a[i] - (unsigned char)b[i];
        if (a[i] == '\0') return 0;
    }
    return 0;
}

#ifndef _USER_FB_INFO_T_
#define _USER_FB_INFO_T_
typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    void* buffer;
} user_fb_info_t;
#endif

static inline int gfx_get_fb_info(user_fb_info_t *info_ptr) {
    return (int)syscall(SYS_GFX_GET_FB_INFO, (uint64_t)info_ptr, 0, 0);
}

static inline int ioctl(int fd, int request, void* argp) {
    return (int)syscall(SYS_IOCTL, (uint64_t)fd, (uint64_t)request, (uint64_t)argp);
}

static inline int mount(const char* mount_point_path, const char* device_node_path, const char* fs_type_name) {
    return (int)syscall(SYS_MOUNT, (uint64_t)mount_point_path, (uint64_t)device_node_path, (uint64_t)fs_type_name);
}

static inline int unmount(const char* mount_point_path) {
    return (int)syscall(SYS_UNMOUNT, (uint64_t)mount_point_path, 0, 0);
}

static inline int input_poll_event(event_t *event) {
    return (int)syscall(SYS_INPUT_POLL_EVENT, (uint64_t)event, 0, 0);
}

int atoi(const char *s);

static inline uint64_t get_ticks() { return syscall(SYS_GET_TICKS, 0, 0, 0); }


/* Timer runs at 100 Hz (see kernel.c timer_init(100)): 1 tick = 10 ms. */
static inline uint64_t uptime_ticks(void) {
    return get_ticks();
}
static inline uint32_t uptime_ms(void) {
    return (uint32_t)(get_ticks() * 10u);
}

static inline void sleep_ms(uint32_t ms) {
    _sys(SYS_SLEEP, ms, 0, 0, 0, 0, 0);
}

static inline unsigned int sleep(unsigned int seconds) {
    _sys(SYS_SLEEP, (uint64_t)seconds * 1000, 0, 0, 0, 0, 0);
    return 0;
}

// Minimal string/memory functions
size_t strlen(const char *s);
int strcmp(const char *s1, const char *s2);
int memcmp(const void *s1, const void *s2, size_t n);
char *strcpy(char *dest, const char *src);
char *strcat(char *dest, const char *src);
char *strrchr(const char *s, int c);
char *strchr(const char *s, int c);
char *strstr(const char *haystack, const char *needle);
char *strncpy(char *dest, const char *src, size_t n);
void *memcpy(void *dest, const void *src, size_t n);
void *memmove(void *dest, const void *src, size_t n);
void *memset(void *s, int c, size_t n);
int atoi(const char *s);
int system(const char *command);
void *malloc(size_t size);
void free(void *ptr);
void *calloc(size_t num, size_t nsize);
void *realloc(void *ptr, size_t size);

static inline void *sbrk(intptr_t increment) {
    return (void *)syscall(SYS_SBRK, (uint64_t)increment, 0, 0);
}

// ---- New ABI wrappers (errno-contract, 6-arg capable) ----
static inline int debugmode_get(void) {
  return (int)_syscall6(SYS_DEBUGMODE_GET, 0, 0, 0, 0, 0, 0);
}
static inline int debugmode_set(int mode) {
  return (int)_sys(SYS_DEBUGMODE_SET, mode, 0, 0, 0, 0, 0);
}
static inline uint32_t getuid(void) {
  return (uint32_t)_syscall6(SYS_GETUID, 0, 0, 0, 0, 0, 0);
}
static inline uint32_t geteuid(void) {
  return (uint32_t)_syscall6(SYS_GETEUID, 0, 0, 0, 0, 0, 0);
}
static inline uint32_t getgid(void) {
  return (uint32_t)_syscall6(SYS_GETGID, 0, 0, 0, 0, 0, 0);
}
static inline uint32_t getegid(void) {
  return (uint32_t)_syscall6(SYS_GETEGID, 0, 0, 0, 0, 0, 0);
}
static inline int setuid(uint32_t uid) {
  return (int)_sys(SYS_SETUID, uid, 0, 0, 0, 0, 0);
}
static inline int setgid(uint32_t gid) {
  return (int)_sys(SYS_SETGID, gid, 0, 0, 0, 0, 0);
}
static inline int seteuid(uint32_t euid) {
  return (int)_sys(SYS_SETEUID, euid, 0, 0, 0, 0, 0);
}
static inline int setegid(uint32_t egid) {
  return (int)_sys(SYS_SETEGID, egid, 0, 0, 0, 0, 0);
}
static inline uint32_t umask(uint32_t m) {
  return (uint32_t)_syscall6(SYS_UMASK, m, 0, 0, 0, 0, 0);
}
static inline int chmod(const char *path, uint32_t mode) {
  return (int)_sys(SYS_CHMOD, (long)path, mode, 0, 0, 0, 0);
}
static inline int fchmod(int fd, uint32_t mode) {
  return (int)_sys(SYS_FCHMOD, fd, mode, 0, 0, 0, 0);
}
static inline int chown(const char *path, uint32_t uid, uint32_t gid) {
  return (int)_sys(SYS_CHOWN, (long)path, uid, gid, 0, 0, 0);
}
static inline int getcwd(char *buf, size_t size) {
  return (int)_syscall6(SYS_GETCWD, (uint64_t)buf, size, 0, 0, 0, 0);
}
static inline int chdir(const char *path) {
  return (int)_sys(SYS_CHDIR, (long)path, 0, 0, 0, 0, 0);
}
static inline uint32_t getpid(void) {
  return (uint32_t)_syscall6(SYS_GETPID, 0, 0, 0, 0, 0, 0);
}
static inline int fork(void) {
  return (int)_sys(SYS_FORK, 0, 0, 0, 0, 0, 0);
}
static inline int kill(uint32_t pid, int sig) {
  return (int)_sys(SYS_KILL, pid, sig, 0, 0, 0, 0);
}
static inline int getpgid(int pid) {
  return (int)_sys(SYS_GETPGID, pid, 0, 0, 0, 0, 0);
}
static inline int getpgrp(void) { return getpgid(0); }
static inline int setpgid(int pid, int pgid) {
  return (int)_sys(SYS_SETPGID, pid, pgid, 0, 0, 0, 0);
}
static inline int tcgetpgrp(int fd) {
  int pgid;
  return _sys(SYS_IOCTL, fd, TIOCGPGRP, (long)&pgid, 0, 0, 0) < 0 ? -1 : pgid;
}
static inline int tcsetpgrp(int fd, int pgid) {
  return (int)_sys(SYS_IOCTL, fd, TIOCSPGRP, (long)&pgid, 0, 0, 0);
}
static inline int sigaction(int sig, const struct sigaction *act, struct sigaction *oldact) {
  return (int)_sys(SYS_SIGACTION, sig, (long)act, (long)oldact, 0, 0, 0);
}
static inline int sigprocmask(int how, const uint32_t *set, uint32_t *oldset) {
  return (int)_sys(SYS_SIGPROCMASK, how, (long)set, (long)oldset, 0, 0, 0);
}
static inline int dup(int fd) {
  return (int)_sys(SYS_DUP, fd, 0, 0, 0, 0, 0);
}
static inline int dup2(int fd, int fd2) {
  return (int)_sys(SYS_DUP2, fd, fd2, 0, 0, 0, 0);
}
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif

static inline int lseek(int fd, int64_t offset, int whence) {
  return (int)_sys(SYS_LSEEK, fd, offset, whence, 0, 0, 0);
}
static inline int fstat(int fd, struct stat *st) {
  return (int)_sys(SYS_FSTAT, fd, (long)st, 0, 0, 0, 0);
}
static inline int shutdown(int fd, int how) {
  return (int)_sys(SYS_SOCK_SHUTDOWN, fd, how, 0, 0, 0, 0);
}
static inline int getsockname(int fd, void *addr, socklen_t *addrlen) {
  return (int)_sys(SYS_GETSOCKNAME, fd, (long)addr, (long)addrlen, 0, 0, 0);
}

// Introspection (KyroOS-specific syscalls)
static inline int proc_list(struct procinfo *buf, size_t max_entries) {
  return (int)_sys(SYS_PROC_LIST, (long)buf, (long)max_entries, 0, 0, 0, 0);
}
static inline int sysinfo_k(struct sysinfo_k *out) {
  return (int)_sys(SYS_SYSINFO, (long)out, 0, 0, 0, 0, 0);
}
static inline int net_ifconf(struct ifinfo *buf, size_t max_entries) {
  return (int)_sys(SYS_NET_IFCONF, (long)buf, (long)max_entries, 0, 0, 0, 0);
}

typedef struct pci_dev_info {
  uint8_t bus;
  uint8_t slot;
  uint8_t func;
  uint16_t vendor_id;
  uint16_t device_id;
  uint8_t class_code;
  uint8_t subclass;
  uint8_t prog_if;
} __attribute__((packed)) pci_dev_info_t;

static inline int pci_list(struct pci_dev_info *buf, size_t max_entries) {
  return (int)_sys(SYS_PCI_LIST, (long)buf, (long)max_entries, 0, 0, 0, 0);
}

// POSIX extensions (waitpid, execve, pipe, mmap, munmap, gethostname, sethostname)
#define WNOHANG 1
#define WUNTRACED 2
#define WCONTINUED 8
#define WIFSTOPPED(s) (((s) & 255) == 127)
#define WSTOPSIG(s) (((s) >> 8) & 255)
#define WIFCONTINUED(s) ((s) == 0xffff)
#define WIFSIGNALED(s) (((s) & 127) != 0 && ((s) & 127) != 127)
#define WTERMSIG(s) ((s) & 127)
#define WIFEXITED(status) (((status) & 0x7F) == 0)
#define WEXITSTATUS(status) (((status) >> 8) & 0xFF)

static inline int waitpid(int32_t pid, int *status, int options) {
  return (int)_sys(SYS_WAITPID, pid, (long)status, options, 0, 0, 0);
}

#define FD_SETSIZE 16
typedef struct { uint32_t bits; } fd_set;
#define FD_ZERO(set) ((set)->bits=0u)
#define FD_SET(fd,set) ((set)->bits |= (1u<<(fd)))
#define FD_CLR(fd,set) ((set)->bits &= ~(1u<<(fd)))
#define FD_ISSET(fd,set) (((set)->bits & (1u<<(fd))) != 0)
int select(int nfds, fd_set *rd, fd_set *wr, fd_set *except, struct timeval *timeout);
int setenv(const char *key,const char *value,int replace);
int unsetenv(const char *key);
int execv(const char *file,char *const argv[]);
int execvp(const char *file,char *const argv[]);
int execl(const char *file,const char *first,...);
int execlp(const char *file,const char *first,...);
int execle(const char *file,const char *first,...);
extern char **environ;
char *getenv(const char *name);
static inline int execve(const char *path, char *const argv[], char *const envp[]) {
  return (int)_sys(SYS_EXEC_IMAGE, (long)path, (long)argv, (long)envp, 0, 0, 0);
}
static inline int kyro_spawn(const char *path, char *const argv[], char *const envp[]) {
  return (int)_sys(SYS_EXECVE, (long)path, (long)argv, (long)envp, 0, 0, 0);
}

static inline int pipe(int fds[2]) {
  return (int)_sys(SYS_PIPE, (long)fds, 0, 0, 0, 0, 0);
}

#define PROT_NONE  0x0
#define PROT_READ  0x1
#define PROT_WRITE 0x2
#define PROT_EXEC  0x4
#define MAP_SHARED 0x01
#define MAP_PRIVATE 0x02
#define MAP_ANONYMOUS 0x20
#define MAP_FAILED ((void *)-1)

static inline void *mmap(void *addr, size_t len, int prot, int flags, int fd, int64_t off) {
  long r = _sys(SYS_MMAP, (long)addr, (long)len, prot, flags, fd, off);
  if (r < 0) return MAP_FAILED;
  return (void *)r;
}

static inline int mprotect(void *addr, size_t len, int prot) {
  return (int)_sys(SYS_MPROTECT, (long)addr, (long)len, prot, 0, 0, 0);
}

static inline int munmap(void *addr, size_t len) {
  return (int)_sys(SYS_MUNMAP, (long)addr, (long)len, 0, 0, 0, 0);
}

static inline int gethostname(char *name, size_t len) {
  return (int)_sys(SYS_GETHOSTNAME, (long)name, (long)len, 0, 0, 0, 0);
}

static inline int sethostname(const char *name, size_t len) {
  return (int)_sys(SYS_SETHOSTNAME, (long)name, (long)len, 0, 0, 0, 0);
}

static inline int get_gpu_info(gpu_info_t *info) {
  return (int)_sys(SYS_GET_GPU_INFO, (long)info, 0, 0, 0, 0, 0);
}

#include <version.h>

typedef struct {
  char name[32];
  char version[32];
  char codename[32];
  char build[32];
  char pretty_name[96];
} kyro_os_version_t;

static inline void kyro_get_os_version(kyro_os_version_t *out) {
  if (!out) return;
  memset(out, 0, sizeof(*out));
  strncpy(out->name, "KyroOS", sizeof(out->name) - 1);
  strncpy(out->version, KYROOS_VERSION_NUM, sizeof(out->version) - 1);
  strncpy(out->codename, KYROOS_CODENAME, sizeof(out->codename) - 1);
  strncpy(out->build, KYROOS_VERSION_BUILD, sizeof(out->build) - 1);
  strncpy(out->pretty_name, KYROOS_VERSION_STRING, sizeof(out->pretty_name) - 1);

  int fd = open("/etc/os-version", O_RDONLY);
  if (fd < 0) return;
  char buf[512];
  int n = read(fd, buf, sizeof(buf) - 1);
  close(fd);
  if (n <= 0) return;
  buf[n] = '\0';

  char *line = buf;
  while (line && *line) {
    char *nl = strchr(line, '\n');
    if (nl) *nl = '\0';
    char *cr = strchr(line, '\r');
    if (cr) *cr = '\0';
    if (strncmp(line, "NAME=", 5) == 0 && line[5]) {
      strncpy(out->name, line + 5, sizeof(out->name) - 1);
    } else if (strncmp(line, "VERSION=", 8) == 0 && line[8]) {
      strncpy(out->version, line + 8, sizeof(out->version) - 1);
    } else if (strncmp(line, "CODENAME=", 9) == 0 && line[9]) {
      strncpy(out->codename, line + 9, sizeof(out->codename) - 1);
    } else if (strncmp(line, "BUILD=", 6) == 0 && line[6]) {
      strncpy(out->build, line + 6, sizeof(out->build) - 1);
    } else if (strncmp(line, "PRETTY_NAME=", 12) == 0 && line[12]) {
      strncpy(out->pretty_name, line + 12, sizeof(out->pretty_name) - 1);
    }
    line = nl ? (nl + 1) : NULL;
  }
}

#endif // KYROLIB_H
