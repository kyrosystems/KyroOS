#include <text_input.h>

typedef struct { char *data; size_t capacity, length; } line_t;

int main(int argc, char **argv) {
    if (argc > 1 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"))) {
        print("Usage: tail [-n COUNT] [FILE|-]\n");
        return 0;
    }
    size_t count;
    FILE *in = line_input(argc,argv,&count);
    if (!in) return 1;
    if (!count) return 0;
    if (count > 65536) { fputs("tail: maximum 65536 lines\n",stderr); return 1; }
    line_t *ring = calloc(count,sizeof(*ring));
    if (!ring) return 1;
    size_t next = 0, filled = 0;
    // Keep an extra scratch line: probing for EOF must not erase the oldest.
    line_t pending = {0};
    ssize_t n;
    while ((n = getline(&pending.data,&pending.capacity,in)) >= 0) {
        pending.length = (size_t)n;
        line_t old = ring[next];
        ring[next] = pending;
        pending = old;
        next = (next+1)%count;
        if (filled < count) filled++;
    }
    int error = ferror(in);
    free(pending.data);
    for (size_t i=0; i<filled; i++) {
        line_t line = ring[(next+count-filled+i)%count];
        if (!error && fwrite(line.data,1,line.length,stdout) != line.length) error = 1;
        free(line.data);
    }
    if (in != stdin) fclose(in);
    free(ring);
    return error;
}
