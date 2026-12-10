#include <text_input.h>

int main(int argc, char **argv) {
    if (argc > 1 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"))) {
        print("Usage: grep [-F] PATTERN [FILE|-]\nSearch for literal text.\n");
        return 0;
    }
    int i = 1;
    if (i < argc && !strcmp(argv[i],"-F")) i++;
    if (i < argc && !strcmp(argv[i],"--")) i++;
    if (i >= argc || argc > i+2) { fputs("grep: expected PATTERN [FILE|-]\n",stderr); return 2; }
    const char *pattern = argv[i++];
    FILE *in = text_input(i < argc ? argv[i] : NULL);
    if (!in) return 2;
    char *line = NULL;
    size_t capacity = 0;
    ssize_t n;
    int status = 1;
    while ((n = getline(&line,&capacity,in)) >= 0) {
        if (!strstr(line,pattern)) continue;
        if (fwrite(line,1,n,stdout) != (size_t)n ||
            (line[n-1] != '\n' && fputs("\n",stdout) < 0)) { status = 2; break; }
        status = 0;
    }
    if (ferror(in)) status = 2;
    if (in != stdin) fclose(in);
    free(line);
    return status;
}
