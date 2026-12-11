#ifndef KYRO_DIRENT_ABI_H
#define KYRO_DIRENT_ABI_H

#include <stdint.h>

#define MAX_FILENAME_LEN 256

/* Both spellings refer to the same fields in the original syscall record. */
struct dirent {
    union { char d_name[MAX_FILENAME_LEN]; char name[MAX_FILENAME_LEN]; };
    union { uint32_t d_ino; uint32_t ino; };
};

#endif
