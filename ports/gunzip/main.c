#include <kyroolib.h>
#include "gzip.h"

static int error(const char *message) {
    write(2,message,strlen(message));
    return 1;
}

static int read_input(const char *path, uint8_t **data) {
    int fd = open(path,O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    int result = -1;
    if (!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size && st.st_size <= GZIP_LIMIT) {
        *data = malloc(st.st_size);
        size_t used = 0;
        while (*data && used < st.st_size) {
            int n = read(fd,*data+used,st.st_size-used);
            if (n <= 0) break;
            used += n;
        }
        if (used == st.st_size) result = (int)used;
    }
    close(fd);
    return result;
}

int main(int argc, char **argv) {
    if (argc != 3 || (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"))) {
        print("Usage: gunzip -t FILE.gz | -c FILE.gz | FILE.gz OUTPUT\n");
        return argc == 2 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h")) ? 0 : 2;
    }
    bool test = !strcmp(argv[1],"-t"), console = !strcmp(argv[1],"-c");
    uint8_t *input = NULL, *output = NULL;
    int n = read_input(argv[test || console ? 2 : 1],&input);
    size_t count = 0;
    int rc = 1;
    if (n < 0) error("gunzip: unreadable, empty or oversized input\n");
    else if (!(output = malloc(GZIP_LIMIT))) error("gunzip: out of memory\n");
    else if (gzip_decode(input,(size_t)n,output,GZIP_LIMIT,&count))
        error("gunzip: corrupt or oversized stream\n");
    else if (test) {
        printf("gunzip: OK (%u bytes)\n",(unsigned)count);
        rc = 0;
    } else {
        int fd = console ? 1 : open(argv[2],O_CREAT|O_EXCL|O_WRONLY);
        if (fd < 0) error("gunzip: cannot create output, refusing to overwrite\n");
        else {
            size_t pos = 0;
            while (pos < count) {
                int wrote = write(fd,output+pos,count-pos);
                if (wrote <= 0) break;
                pos += wrote;
            }
            int failed = !console && close(fd) < 0;
            if (pos == count && !failed) rc = 0;
            else {
                if (!console) unlink(argv[2]);
                error("gunzip: write failed\n");
            }
        }
    }
    free(output);
    free(input);
    return rc;
}
