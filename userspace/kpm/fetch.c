#include <kpm.h>

int load_file(const char *path, size_t limit, uint8_t **out) {
    struct stat st;
    *out = NULL;
    if (stat(path,&st) || !S_ISREG(st.st_mode) || !st.st_size || st.st_size > limit) return -1;
    int fd = open(path,O_RDONLY);
    if (fd < 0) return -1;
    uint8_t *buf = malloc(st.st_size+1);
    size_t off = 0;
    while (buf && off < st.st_size) {
        int n = read(fd,buf+off,st.st_size-off);
        if (n <= 0) break;
        off += n;
    }
    close(fd);
    if (off != st.st_size) { free(buf); return -1; }
    buf[off] = 0;
    *out = buf;
    return (int)off;
}

int save_file(const char *path, const void *buf, size_t size, bool create) {
    int fd = open(path,O_WRONLY | (create ? O_CREAT|O_EXCL : O_TRUNC));
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < size) {
        int n = write(fd,(const uint8_t *)buf+off,size-off);
        if (n <= 0) break;
        off += n;
    }
    close(fd);
    if (off == size) return 0;
    if (create) unlink(path);
    return -1;
}

bool verified(const package_t *p, const uint8_t *data, size_t size) {
    const char *hex = "0123456789abcdef";
    uint8_t hash[32];
    if (sha256(data,size,hash)) return false;
    for (int i = 0; i < 32; i++)
        if (hex[hash[i]>>4] != p->hash[2*i] || hex[hash[i]&15] != p->hash[2*i+1]) return false;
    return true;
}

int fetch(const package_t *p, uint8_t **out) {
    char path[96];
    const char *src = p->source;
    bool remote = *src != '/';
    if (remote) {
        snprintf(path,sizeof(path),CACHE "download-%u",getpid());
        if (!access(path,F_OK)) return -1;
        char *args[] = {"/bin/wget","--bounded","-O",path,(char *)src,NULL};
        int pid = kyro_spawn(args[0],args,NULL), status = 0;
        if (pid < 0 || waitpid(pid,&status,0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) {
            unlink(path);
            print("kpm: download failed\n");
            return -1;
        }
        src = path;
    }
    int n = load_file(src,MAX_PAYLOAD,out);
    if (remote) unlink(path);
    if (n < 0 || !verified(p,*out,n)) {
        print("kpm: missing, oversized or SHA-256 mismatch\n");
        free(*out);
        *out = NULL;
        return -1;
    }
    return n;
}

// A catalog contains only length-prefixed manifests. Verify the pinned bytes
// and validate every entry before publishing any file into /etc/kpm.
typedef struct {
    char id[49];
    unsigned offset, size;
} index_entry_t;

static int decode_entry(uint8_t *raw, unsigned n, index_entry_t *entry) {
    if (!n || n > MAX_MANIFEST) return 1;
    char text[MAX_MANIFEST+1];
    memcpy(text,raw,n);
    text[n] = 0;
    package_t p;
    if (strlen(text) != n || parse_manifest(text,&p)) return 1;
    strcpy(entry->id,p.id);
    entry->size = n;
    return 0;
}

static int decode_catalog(uint8_t *raw, unsigned n, index_entry_t *entries) {
    if (n < 5 || memcmp(raw,"KPM1\n",5)) {
        entries[0].offset = 0;
        return decode_entry(raw,n,entries) ? 0 : 1;
    }
    unsigned at = 5;
    int count = 0;
    while (at < n) {
        if (count == MAX_INDEX || n-at < 2) return 0;
        unsigned len = raw[at] | ((unsigned)raw[at+1] << 8);
        at += 2;
        if (len > n-at || decode_entry(raw+at,len,&entries[count])) return 0;
        for (int i = 0; i < count; i++)
            if (!strcmp(entries[i].id,entries[count].id)) return 0;
        entries[count++].offset = at;
        at += len;
    }
    return count;
}

static void stage_path(char *path, int slot) {
    snprintf(path,96,CACHE "index-%u-%u",getpid(),(unsigned)slot);
}

int update_manifest(const char *source, const char *pin) {
    package_t transport = {0};
    if (strlen(source) >= sizeof(transport.source) ||
        (strncmp(source,"http://",7) && strncmp(source,"https://",8)) || strlen(pin) != 64) return 2;
    strcpy(transport.source,source);
    strcpy(transport.hash,pin);
    uint8_t *raw = NULL;
    int n = fetch(&transport,&raw);
    if (n < 0) return 1;
    index_entry_t *entries = malloc(MAX_INDEX*sizeof(*entries));
    if (!entries) { free(raw); return 1; }
    int count = decode_catalog(raw,n,entries), staged = 0, committed = 0;
    char tmp[96], dest[96];
    if (!count) print("kpm: invalid catalog or manifest\n");
    for (; staged < count; staged++) {
        stage_path(tmp,staged);
        if (save_file(tmp,raw+entries[staged].offset,entries[staged].size,true)) break;
    }
    free(raw);
    if (staged == count) {
        for (; committed < count; committed++) {
            stage_path(tmp,committed);
            snprintf(dest,sizeof(dest),REPO "%s.kpm",entries[committed].id);
            if (rename(tmp,dest)) break;
            printf("kpm: indexed %s\n",entries[committed].id);
        }
    }
    for (int i = committed; i < staged; i++) {
        stage_path(tmp,i);
        unlink(tmp);
    }
    free(entries);
    if (committed != count) print("kpm: catalog update incomplete\n");
    return !count || committed != count;
}
