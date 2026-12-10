#include <kyroolib.h>
#include <errno.h>

static int copy(int fd) {
    char buf[2048];
    for (;;) {
        int n = read(fd,buf,sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return n;
        for (int off = 0; off < n;) {
            int w = write(1,buf+off,n-off);
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) return -1;
            off += w;
        }
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"))) {
        print("Usage: cat [FILE]...\nRead standard input for '-' or no files.\n");
        return 0;
    }
    int failed = 0;
    for (int i=1; i<argc || (argc==1 && i==1); i++) {
        bool input = argc==1 || !strcmp(argv[i],"-");
        int fd = input ? 0 : open(argv[i],O_RDONLY);
        if (fd < 0) {
            const char msg[] = "cat: cannot open file\n";
            write(2,msg,sizeof(msg)-1);
            failed = 1;
            continue;
        }
        if (copy(fd) < 0) failed = 1;
        if (!input) close(fd);
    }
    return failed;
}
