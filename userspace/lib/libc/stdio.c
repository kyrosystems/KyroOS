#include "stdio.h"
#include "kyroolib.h"
#include <errno.h>

static FILE _stdin_file  = {.fd = 0, .eof = 0, .error = 0, .unget = -1};
static FILE _stdout_file = {.fd = 1, .eof = 0, .error = 0, .unget = -1};
static FILE _stderr_file = {.fd = 2, .eof = 0, .error = 0, .unget = -1};

FILE *stdin  = &_stdin_file;
FILE *stdout = &_stdout_file;
FILE *stderr = &_stderr_file;

FILE *fopen(const char *path, const char *mode) {
    int flags = 0;
    if (strchr(mode, 'w')) {
        flags = O_WRONLY | O_CREAT | O_TRUNC;
        if (strchr(mode, '+')) flags = O_RDWR | O_CREAT | O_TRUNC;
    } else if (strchr(mode, 'a')) {
        flags = O_WRONLY | O_CREAT | O_APPEND;
        if (strchr(mode, '+')) flags = O_RDWR | O_CREAT | O_APPEND;
    } else {
        flags = O_RDONLY;
        if (strchr(mode, '+')) flags = O_RDWR;
    }

    int fd = open(path, flags);
    if (fd < 0) return NULL;

    FILE *f = (FILE *)malloc(sizeof(FILE));
    if (!f) { close(fd); return NULL; }
    f->child_pid = 0;
    f->fd = fd;
    f->eof = 0;
    f->error = 0;
    f->unget = -1;
    return f;
}

int fileno(FILE *stream) {
    if (!stream || stream->fd < 0) { errno = EBADF; return -1; }
    return stream->fd;
}

static int command_status(int pid) {
    int status, rc;
    do rc = waitpid(pid, &status, 0); while (rc < 0 && errno == EINTR);
    return rc < 0 ? -1 : status;
}

int system(const char *command) {
    if (!command) return access("/bin/sh", X_OK) == 0;
    char *av[] = {"sh", "-c", (char *)command, "sh", NULL};
    print_flush();
    int pid = kyro_spawn("/bin/sh", av, environ);
    if (pid < 0)
        return errno == ENOENT || errno == EACCES || errno == ENOEXEC ? 127 << 8 : -1;
    return command_status(pid);
}

FILE *popen(const char *command, const char *mode) {
    if (!command || !mode || (*mode != 'r' && *mode != 'w') || mode[1]) {
        errno = EINVAL;
        return NULL;
    }
    FILE *stream = malloc(sizeof(*stream));
    if (!stream) { errno = ENOMEM; return NULL; }
    int fds[2];
    if (pipe(fds) < 0) { free(stream); return NULL; }
    int local = fds[*mode == 'w'], remote = fds[*mode == 'r'];
    int target = *mode == 'r' ? 1 : 0;
    // Future popen children must not keep an older writer open across exec.
    if (fcntl(local,F_SETFD,FD_CLOEXEC) < 0) goto fail;
    print_flush();
    int pid = fork();
    if (pid < 0) goto fail;
    if (!pid) {
        close(local);
        if (remote != target) {
            if (dup2(remote,target) < 0) exit(127);
            close(remote);
        }
        execl("/bin/sh","sh","-c",command,"sh",(char *)NULL);
        exit(127);
        __builtin_unreachable();
    }
    close(remote);
    *stream = (FILE){.fd=local,.unget=-1,.child_pid=pid};
    return stream;
fail: {
        int error = errno;
        close(local);
        close(remote);
        free(stream);
        errno = error;
        return NULL;
    }
}

int pclose(FILE *stream) {
    if (!stream || stream->child_pid <= 0) { errno = EINVAL; return -1; }
    int pid = stream->child_pid;
    int rc = close(stream->fd), error = errno;
    free(stream);
    int status = command_status(pid);
    if (rc < 0) { errno = error; return -1; }
    return status;
}

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (!stream || size == 0 || nmemb == 0) return 0;
    if (nmemb > SIZE_MAX/size) { errno = EOVERFLOW; stream->error = 1; return 0; }
    size_t total_bytes = size * nmemb;
    size_t read_bytes = 0;
    uint8_t *dest = (uint8_t *)ptr;

    if (stream->unget != -1 && total_bytes > 0) {
        *dest++ = (uint8_t)stream->unget;
        stream->unget = -1;
        read_bytes++;
    }

    while (read_bytes < total_bytes) {
        int r = read(stream->fd, dest, total_bytes - read_bytes);
        if (r < 0) {
            stream->error = 1;
            break;
        } else if (r == 0) {
            stream->eof = 1;
            break;
        } else {
            dest += r;
            read_bytes += r;
        }
    }
    return read_bytes / size;
}

size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (!stream || size == 0 || nmemb == 0) return 0;
    if (nmemb > SIZE_MAX/size) { errno = EOVERFLOW; stream->error = 1; return 0; }
    size_t total_bytes = size * nmemb;
    int w = write(stream->fd, ptr, total_bytes);
    if (w < 0) {
        stream->error = 1;
        return 0;
    }
    return (size_t)w / size;
}

int fseek(FILE *stream, long offset, int whence) {
    if (!stream) return -1;
    stream->unget = -1;
    stream->eof = 0;
    int r = lseek(stream->fd, offset, whence);
    return (r < 0) ? -1 : 0;
}

long ftell(FILE *stream) {
    if (!stream) return -1;
    return (long)lseek(stream->fd, 0, SEEK_CUR);
}

int fclose(FILE *stream) {
    if (!stream) return -1;
    if (stream->child_pid > 0) return pclose(stream);
    int rc = close(stream->fd);
    stream->fd = -1;
    if (stream != stdin && stream != stdout && stream != stderr) {
        free(stream);
    }
    return rc;
}

int feof(FILE *stream) {
    return stream ? stream->eof : 1;
}

int ferror(FILE *stream) {
    return stream ? stream->error : 1;
}

int fflush(FILE *stream) {
    (void)stream;
    print_flush();
    return 0;
}

int fgetc(FILE *stream) {
    if (!stream) return EOF;
    if (stream->unget != -1) {
        int c = stream->unget;
        stream->unget = -1;
        return c;
    }
    uint8_t b;
    int r = read(stream->fd, &b, 1);
    if (r <= 0) {
        if (r == 0) stream->eof = 1;
        else stream->error = 1;
        return EOF;
    }
    return (int)b;
}

int ungetc(int c, FILE *stream) {
    if (!stream || c == EOF) return EOF;
    stream->unget = c;
    stream->eof = 0;
    return c;
}

ssize_t getdelim(char **line, size_t *capacity, int delimiter, FILE *stream) {
    if (!line || !capacity || !stream) { errno = EINVAL; return -1; }
    size_t used = 0;
    for (;;) {
        int c = fgetc(stream);
        if (c == EOF) {
            if (!used || ferror(stream)) return -1;
            break;
        }
        if (!*line || *capacity <= used+1) {
            if (used > (size_t)INTPTR_MAX/2-2) {
                errno = EOVERFLOW;
                stream->error = 1;
                return -1;
            }
            size_t next = used < 64 ? 128 : (used+2)*2;
            char *p = realloc(*line,next);
            if (!p) { errno = ENOMEM; stream->error = 1; return -1; }
            *line = p;
            *capacity = next;
        }
        (*line)[used++] = (char)c;
        if (c == (unsigned char)delimiter) break;
    }
    (*line)[used] = 0;
    return (ssize_t)used;
}

ssize_t getline(char **line, size_t *capacity, FILE *stream) {
    return getdelim(line,capacity,'\n',stream);
}

char *fgets(char *s, int size, FILE *stream) {
    if (!s || size <= 0 || !stream) return NULL;
    int idx = 0;
    while (idx < size - 1) {
        int c = fgetc(stream);
        if (c == EOF) {
            if (idx == 0) return NULL;
            break;
        }
        s[idx++] = (char)c;
        if (c == '\n') break;
    }
    s[idx] = '\0';
    return s;
}

int fputs(const char *s, FILE *stream) {
    if (!s || !stream) return EOF;
    size_t len = strlen(s);
    return (fwrite(s, 1, len, stream) == len) ? 0 : EOF;
}

int putchar(int c) {
    char ch = (char)c;
    write(1, &ch, 1);
    return c;
}

int vsnprintf(char *str, size_t size, const char *format, va_list ap) {
    return _kyro_vsnprintf(str, size, format, ap);
}
