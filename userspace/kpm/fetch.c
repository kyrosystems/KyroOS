#include <kpm.h>
#include <errno.h>

int load_file(const char *path, size_t limit, uint8_t **out) {
    struct stat st;
    *out = NULL;
    int fd = open(path,O_RDONLY);
    if (fd < 0) return -1;
    if (fstat(fd,&st) || !S_ISREG(st.st_mode) || !st.st_size || st.st_size > limit) {
        close(fd);
        return -1;
    }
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

// Downloaded metadata lives in one immutable generation per KPM invocation.
// KPS1 | SHA256(records) | records. Each record has a source URL digest,
// a little-endian length and the original manifest. The high bit denotes
// a withdrawn ID that would otherwise fall back to an old boot manifest.
#define SNAPSHOT REPO ".catalog"
#define MAX_RECORDS 512
#define HEADER 36u
#define MAX_STORE (HEADER + MAX_RECORDS*(34u+MAX_MANIFEST))
typedef struct {
    index_entry_t entry;
    const uint8_t *owner;
    bool withdrawn;
} stored_t;

static struct {
    uint8_t *raw;
    stored_t *items;
    unsigned count;
    int state;
} view;

static stored_t *find_record(const char *id) {
    for (unsigned i=0;i<view.count;i++)
        if (!strcmp(view.items[i].entry.id,id)) return view.items+i;
    return NULL;
}

static int read_snapshot(void) {
    if (view.state) return view.state < 0;
    view.state=-1;
    struct stat st;
    if (stat(SNAPSHOT,&st)) {
        if (errno!=ENOENT) return 1;
        view.state=1;
        return 0;
    }
    int length=load_file(SNAPSHOT,MAX_STORE,&view.raw);
    uint8_t digest[32];
    if (length<=(int)HEADER || memcmp(view.raw,"KPS1",4) ||
        sha256(view.raw+HEADER,length-HEADER,digest) || memcmp(digest,view.raw+4,32)) return 1;
    view.items=calloc(MAX_RECORDS,sizeof *view.items);
    if (!view.items) return 1;
    unsigned n=length;
    for (unsigned pos=HEADER;pos<n;) {
        if (view.count==MAX_RECORDS || n-pos<34) return 1;
        stored_t *record=view.items+view.count;
        record->owner=view.raw+pos;
        pos+=32;
        unsigned len=view.raw[pos] | ((unsigned)view.raw[pos+1]<<8);
        pos+=2;
        record->withdrawn=(len&0x8000)!=0;
        len&=0x7fff;
        if (!len || len>n-pos) return 1;
        index_entry_t *e=&record->entry;
        e->offset=pos;
        if (record->withdrawn) {
            if (len>=sizeof e->id) return 1;
            memcpy(e->id,view.raw+pos,len);
            if (strlen(e->id)!=len || !valid_id(e->id)) return 1;
            e->size=len;
        } else if (decode_entry(view.raw+pos,len,e)) return 1;
        if (find_record(e->id)) return 1;
        ++view.count;
        pos+=len;
    }
    view.state=1;
    return 0;
}

static int unpack(const index_entry_t *e, package_t *pkg) {
    char text[MAX_MANIFEST+1];
    memcpy(text,view.raw+e->offset,e->size);
    text[e->size]=0;
    return parse_manifest(text,pkg);
}

int catalog_lookup(const char *id, package_t *pkg) {
    if (read_snapshot()) { print("kpm: cannot validate local catalog\n"); return -1; }
    stored_t *item=find_record(id);
    if (!item) return 0;
    if (item->withdrawn || unpack(&item->entry,pkg)) return -1;
    return 1;
}

int catalog_search(const char *query) {
    if (read_snapshot()) { print("kpm: cannot validate local catalog\n"); return -1; }
    int count=0;
    for (unsigned i=0;i<view.count;i++) {
        stored_t *item=view.items+i;
        if (item->withdrawn || (*query && !strstr(item->entry.id,query))) continue;
        package_t pkg;
        if (unpack(&item->entry,&pkg)) return -1;
        printf("%s %s [%s]\n",pkg.id,pkg.version,pkg.type);
        count++;
    }
    return count;
}

static void append(uint8_t *dst, unsigned *pos, const uint8_t owner[32],
                   const uint8_t *data, unsigned len, bool withdrawn) {
    uint8_t *p=dst+*pos;
    memcpy(p,owner,32);
    p[32]=len;
    p[33]=(len>>8) | (withdrawn ? 0x80 : 0);
    memcpy(p+34,data,len);
    *pos+=34+len;
}

static int publish(const char *source, uint8_t *raw, index_entry_t *incoming, int count) {
    uint8_t owner[32];
    if (sha256((const uint8_t *)source,strlen(source),owner) || read_snapshot()) return 1;
    unsigned cap=view.count+(unsigned)count;
    if (cap>MAX_RECORDS) cap=MAX_RECORDS;
    uint8_t *next=malloc(HEADER+cap*(34u+MAX_MANIFEST));
    if (!next) return 1;
    unsigned pos=HEADER, kept=0, removed=0;
    int rc=1;
    memcpy(next,"KPS1",4);
    for (unsigned i=0;i<view.count;i++) {
        stored_t *record=view.items+i;
        index_entry_t *e=&record->entry;
        int j=0;
        while (j<count && strcmp(incoming[j].id,e->id)) ++j;
        if (j<count) continue; // An explicit pinned import replaces this ID.
        if (!memcmp(record->owner,owner,32) && !record->withdrawn) {
            char seed[96];
            snprintf(seed,sizeof seed,REPO "%s.kpm",e->id);
            ++removed;
            if (access(seed,F_OK)) {
                if (errno==ENOENT) continue;
                goto done;
            }
            append(next,&pos,owner,(const uint8_t *)e->id,strlen(e->id),true);
        } else {
            append(next,&pos,record->owner,view.raw+e->offset,e->size,record->withdrawn);
        }
        kept++;
    }
    if (kept+(unsigned)count>MAX_RECORDS) {
        print("kpm: local catalog full\n");
        goto done;
    }
    for (int i=0;i<count;i++)
        append(next,&pos,owner,raw+incoming[i].offset,incoming[i].size,false);
    if (sha256(next+HEADER,pos-HEADER,next+4)) goto done;
    char tmp[96];
    snprintf(tmp,sizeof tmp,CACHE "catalog-%u",getpid());
    if (save_file(tmp,next,pos,true)) goto done;
    if (chmod(tmp,0644) || rename(tmp,SNAPSHOT)) { unlink(tmp); goto done; }
    for (int i=0;i<count;i++) printf("kpm: indexed %s\n",incoming[i].id);
    if (removed) printf("kpm: retired %u catalog entries\n",removed);
    rc=0;
done:
    free(next);
    return rc;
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
    int count = decode_catalog(raw,n,entries);
    int rc=1;
    if (!count) print("kpm: invalid catalog or manifest\n");
    else if ((rc=publish(source,raw,entries,count))) print("kpm: catalog unchanged, publication failed\n");
    free(raw);
    free(entries);
    return rc;
}
