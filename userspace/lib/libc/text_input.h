#ifndef KYRO_TEXT_INPUT_H
#define KYRO_TEXT_INPUT_H
#include <stdio.h>
#include <errno.h>

static inline FILE *text_input(const char *path) {
    if (!path || !strcmp(path,"-")) return stdin;
    FILE *f = fopen(path,"r");
    if (!f) fputs("cannot open input file\n",stderr);
    return f;
}

// Shared head/tail syntax for the single input stream supported by KyroOS.
static inline FILE *line_input(int argc, char **argv, size_t *count) {
    *count = 10;
    int index = 1;
    if (argc > 1 && !strcmp(argv[1],"-n")) {
        if (argc < 3 || !argv[2][0]) goto invalid;
        *count = 0;
        for (const char *s = argv[2]; *s; s++) {
            unsigned d = *s - '0';
            if (d > 9 || *count > (SIZE_MAX-d)/10) goto invalid;
            *count = *count*10+d;
        }
        index += 2;
    }
    if (index < argc && !strcmp(argv[index],"--")) index++;
    if (index+1 < argc) goto invalid;
    return text_input(index < argc ? argv[index] : NULL);
invalid:
    fputs("expected [-n COUNT] [FILE|-]\n",stderr);
    return NULL;
}
#endif
