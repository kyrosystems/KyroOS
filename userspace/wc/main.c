#include <text_input.h>

enum { LINES=1, WORDS=2, BYTES=4 };

static void show(uint64_t *counts, int fields, const char *name) {
    int printed=0;
    for (int i=0; i<3; i++) if (fields & (1<<i)) {
        if (printed++) print(" ");
        print_u64(counts[i]);
    }
    if (name) { print(" "); print(name); }
    print("\n");
}

int main(int argc, char **argv) {
    int fields=0, first=1;
    for (; first<argc; first++) {
        const char *s = argv[first];
        if (*s != '-' || !s[1]) break;
        if (!strcmp(s,"--")) { first++; break; }
        if (!strcmp(s,"--help") || !strcmp(s,"-h")) {
            print("Usage: wc [-lwc] [FILE|-]...\n");
            return 0;
        }
        for (s++; *s; s++) {
            if (*s == 'l') fields |= LINES;
            else if (*s == 'w') fields |= WORDS;
            else if (*s == 'c') fields |= BYTES;
            else { fputs("wc: unsupported option\n",stderr); return 1; }
        }
    }
    if (!fields) fields = LINES|WORDS|BYTES;
    uint64_t totals[3] = {0};
    int failed=0;
    int files = first == argc ? 1 : argc-first;
    for (int i=0;i<files;i++) {
        const char *name = first == argc ? NULL : argv[first+i];
        FILE *in = text_input(name);
        if (!in) { failed=1; continue; }
        uint64_t counts[3] = {0};
        unsigned char buf[2048];
        bool word = false;
        int n;
        while ((n=read(fileno(in),buf,sizeof(buf)))>0) {
            counts[2] += n;
            for (int j=0;j<n;j++) {
                unsigned char c = buf[j];
                if (c == '\n') counts[0]++;
                bool space = c == ' ' || (c >= '\t' && c <= '\r');
                if (!space && !word) counts[1]++;
                word = !space;
            }
        }
        if (n<0) failed=1;
        if (in != stdin) fclose(in);
        for (int j=0;j<3;j++) totals[j] += counts[j];
        show(counts,fields,name);
    }
    if (files>1) show(totals,fields,"total");
    return failed;
}
