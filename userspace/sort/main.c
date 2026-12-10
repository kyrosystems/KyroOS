#include <text_input.h>

// In-place heap sort uses bounded stack space regardless of input order.
static void sift(char **lines, size_t root, size_t count) {
    for (size_t child=root*2+1; child<count; child=root*2+1) {
        if (child+1 < count && strcmp(lines[child],lines[child+1]) < 0) child++;
        if (strcmp(lines[root],lines[child]) >= 0) break;
        char *tmp = lines[child];
        lines[child] = lines[root];
        lines[root] = tmp;
        root = child;
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"))) {
        print("Usage: sort [FILE|-]\nSort text lines in byte order.\n");
        return 0;
    }
    if (argc > 2) { fputs("sort: expected one input\n",stderr); return 1; }
    FILE *in = text_input(argc > 1 ? argv[1] : NULL);
    if (!in) return 1;
    char **lines = NULL, *line = NULL;
    size_t total = 0, allocated = 0, capacity = 0;
    ssize_t n;
    int error = 0;
    while ((n = getline(&line,&capacity,in)) >= 0) {
        if (total == allocated) {
            if (allocated > SIZE_MAX/2/sizeof(*lines)) { error = 1; break; }
            allocated = allocated ? allocated*2 : 32;
            char **p = realloc(lines,allocated*sizeof(*p));
            if (!p) { error = 1; break; }
            lines = p;
        }
        if (line[n-1] == '\n') line[n-1] = 0;
        lines[total++] = line;
        line = NULL;
        capacity = 0;
    }
    free(line);
    if (ferror(in)) error = 1;
    if (in != stdin) fclose(in);
    for (size_t i=total/2; i>0; i--) sift(lines,i-1,total);
    for (size_t n=total; n>1; n--) {
        char *tmp = lines[n-1];
        lines[n-1] = lines[0];
        lines[0] = tmp;
        sift(lines,0,n-1);
    }
    for (size_t i=0; i<total; i++) {
        if (!error && (fputs(lines[i],stdout)<0 || fputs("\n",stdout)<0)) error = 1;
        free(lines[i]);
    }
    free(lines);
    return error;
}
