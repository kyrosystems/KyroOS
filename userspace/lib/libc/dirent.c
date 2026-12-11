#include "dirent.h"
#include "kyroolib.h"
#include <errno.h>

struct kyro_dir_stream {
    int fd;
    struct dirent entry;
};

static DIR *new_stream(int fd) {
    DIR *dir = malloc(sizeof(*dir));
    if (dir) dir->fd = fd;
    else errno = ENOMEM;
    return dir;
}

DIR *opendir(const char *path) {
    int fd = openat(AT_FDCWD, path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return NULL;
    DIR *dir = new_stream(fd);
    if (!dir) {
        close(fd);
        errno = ENOMEM;
    }
    return dir;
}

DIR *fdopendir(int fd) {
    struct stat st;
    if (fstat(fd, &st) < 0) {
        /* fstat currently handles VFS files only. A live pipe or socket is
           a valid descriptor, but cannot supply a directory stream. */
        if (errno == EBADF && fcntl(fd, F_GETFD) >= 0) errno = ENOTDIR;
        return NULL;
    }
    if (!S_ISDIR(st.st_mode)) {
        errno = ENOTDIR;
        return NULL;
    }
    return new_stream(fd);
}

struct dirent *readdir(DIR *dir) {
    return _sys(SYS_READDIR_NEXT, dir->fd, (long)&dir->entry, 0, 0, 0, 0) > 0
        ? &dir->entry : NULL;
}

int dirfd(DIR *dir) {
    return dir->fd;
}

long telldir(DIR *dir) {
    return _sys(SYS_LSEEK, dir->fd, 0, SEEK_CUR, 0, 0, 0);
}

void seekdir(DIR *dir, long position) {
    _sys(SYS_LSEEK, dir->fd, position, SEEK_SET, 0, 0, 0);
}

void rewinddir(DIR *dir) {
    seekdir(dir, 0);
}

int closedir(DIR *dir) {
    int fd = dir->fd;
    free(dir);
    return close(fd);
}
