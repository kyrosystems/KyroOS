#include "kyroolib.h"
#include <errno.h>

int main(int argc, char *argv[]) {
    if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print("Usage: rmmod MODULE_NAME\n");
        print("Unload a kernel module.\n");
        print_flush();
        return 0;
    }
    if (argc < 2) {
        puts("Usage: rmmod <module_name>\n");
        return 1;
    }

    int fd = open("/dev/lkm", O_WRONLY);
    if (fd < 0) {
        puts("rmmod: cannot open /dev/lkm\n");
        return 1;
    }

    int rc = ioctl(fd, 2, argv[1]);
    int failure = errno;
    close(fd);
    if (rc < 0 && failure == EBUSY) {
        print("rmmod: module or loader busy, check lsmod\n");
        return 1;
    }
    if (rc < 0) {
        puts("rmmod: failed to unload module '");
        puts(argv[1]);
        puts("'\n");
        return 1;
    }

    puts("rmmod: module '");
    puts(argv[1]);
    puts("' unloaded\n");
    return 0;
}
