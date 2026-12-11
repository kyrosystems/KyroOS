#ifndef KYRO_DIRENT_H
#define KYRO_DIRENT_H

#include <stddef.h>
#include "dirent_abi.h"

/* In a mixed-source application kyro_readdir_at remains available by name. */
#ifdef readdir
#undef readdir
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t ino_t;
typedef struct kyro_dir_stream DIR;
DIR *opendir(const char *path);
DIR *fdopendir(int fd);
struct dirent *readdir(DIR *dir);
int dirfd(DIR *dir);
long telldir(DIR *dir);
void seekdir(DIR *dir, long position);
void rewinddir(DIR *dir);
int closedir(DIR *dir);

#ifdef __cplusplus
}
#endif
#endif
