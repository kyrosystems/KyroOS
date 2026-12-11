#include <kyroolib.h>
#include <errno.h>

int main(int argc, char **argv) {
    if (argc > 1 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        print("Usage: rm [-f] [--] FILE...\nRemove files. With -f, ignore missing operands and files.\n");
        return 0;
    }
    bool force = false;
    int first = 1;
    for (; first < argc; first++) {
        const char *opt = argv[first];
        if (!strcmp(opt, "--")) { first++; break; }
        if (!strcmp(opt, "-f")) { force = true; continue; }
        if (opt[0] != '-' || !opt[1]) break;
        print("rm: unsupported option\n");
        return 1;
    }
    if (first == argc && !force) {
        print("rm: expected a file operand\n");
        return 1;
    }
    int failed = 0;
    for (int i = first; i < argc; i++) {
        if (unlink(argv[i]) == 0 || (force && errno == ENOENT)) continue;
        char message[320];
        snprintf(message, sizeof(message), "rm: cannot remove '%s' (errno %d)\n", argv[i], errno);
        write(2, message, strlen(message));
        failed = 1;
    }
    return failed;
}
