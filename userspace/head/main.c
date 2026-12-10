#include <text_input.h>

int main(int argc, char **argv) {
    if (argc > 1 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"))) {
        print("Usage: head [-n COUNT] [FILE|-]\n");
        return 0;
    }
    size_t remaining;
    FILE *in = line_input(argc,argv,&remaining);
    if (!in) return 1;
    unsigned char buf[2048];
    size_t used = 0;
    int c;
    while (remaining && (c = fgetc(in)) != EOF) {
        buf[used++] = c;
        if (c == '\n') remaining--;
        if (used == sizeof(buf) || c == '\n') {
            if (fwrite(buf,1,used,stdout) != used) break;
            used = 0;
        }
    }
    int error = ferror(in) || ferror(stdout) || (used && fwrite(buf,1,used,stdout) != used);
    if (in != stdin) fclose(in);
    return error;
}
