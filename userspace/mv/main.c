#include <kyroolib.h>

int main(int argc, char **argv) {
    if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print("Usage: mv SOURCE DEST\n");
        print("Move (rename) files.\n");
        print_flush();
        return 0;
    }
    if (argc < 3) {
        print("Usage: mv <source> <destination>\n");
        return 1;
    }

    const char *src = argv[1];
    const char *dst = argv[2];

    if (!rename(src,dst)) return 0;
    printf("mv: cannot rename %s to %s (errno %d)\n",src,dst,errno);
    return 1;
}
