#include <kyroolib.h>
#include <errno.h>

static int copy_data(int from, int to) {
    char buf[8192];
    for (;;) {
        int n = read(from, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return n;
        for (int off = 0; off < n;) {
            int w = write(to, buf + off, n - off);
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) return -1;
            off += w;
        }
    }
}

int main(int argc, char **argv) {
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        print("Usage: cp [--] SOURCE DEST\nCopy to a file or into an existing directory.\n");
        return 0;
    }
    int first = argc > 1 && !strcmp(argv[1], "--") ? 2 : 1;
    if (argc != first + 2) {
        print("Usage: cp [--] SOURCE DEST\n");
        return 1;
    }
    const char *src = argv[first], *dst = argv[first + 1];
    struct stat input, output;
    char path[MAX_FILENAME_LEN];
    if (stat(dst, &output) == 0 && S_ISDIR(output.st_mode)) {
        const char *base = strrchr(src, '/');
        base = base ? base + 1 : src;
        if (!*base || snprintf(path, sizeof(path), "%s/%s", dst, base) >= (int)sizeof(path)) {
            print("cp: invalid destination path\n");
            return 1;
        }
        dst = path;
    }
    int from = open(src, O_RDONLY);
    if (from < 0 || fstat(from, &input) < 0 || S_ISDIR(input.st_mode)) {
        printf("cp: cannot copy '%s'\n", src);
        if (from >= 0) close(from);
        return 1;
    }
    int to = openat(AT_FDCWD, dst, O_WRONLY | O_CREAT, input.st_mode & 0777);
    int rc = -1;
    if (to >= 0 && fstat(to, &output) == 0) {
        if (S_ISREG(input.st_mode) && S_ISREG(output.st_mode) && input.st_ino == output.st_ino) {
            print("cp: source and destination are the same file\n");
        } else if (!S_ISREG(output.st_mode) || ftruncate(to, 0) == 0) {
            rc = copy_data(from, to);
        }
    }
    if (to >= 0 && close(to) < 0) rc = -1;
    close(from);
    if (rc < 0) printf("cp: could not copy '%s' to '%s'\n", src, dst);
    return rc < 0;
}
