#include <kpm.h>

bool valid_id(const char *s) {
    if (!s || !*s || *s == '.' || *s == '-' || strlen(s) > 48 || strstr(s,"..")) return false;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
              (*s >= '0' && *s <= '9') || strchr("._-",*s))) return false;
    return true;
}

// Returns one ID, zero at end of list or -1 for an invalid component.
int next_dependency(const char **cursor, char id[49]) {
    const char *s = *cursor;
    if (!*s) return 0;
    const char *end = strchr(s,',');
    if (end && !end[1]) return -1;
    size_t n = end ? (size_t)(end-s) : strlen(s);
    if (!n || n > 48) return -1;
    memcpy(id,s,n);
    id[n] = 0;
    *cursor = s+n+(end != NULL);
    return valid_id(id) ? 1 : -1;
}

static bool valid_dependencies(const package_t *p) {
    char id[49], previous[49];
    const char *cursor = p->depends;
    while (*cursor) {
        const char *start = cursor;
        if (next_dependency(&cursor,id) != 1 || !strcmp(id,p->id)) return false;
        const char *scan = p->depends;
        while (scan < start) {
            if (next_dependency(&scan,previous) != 1 || !strcmp(id,previous)) return false;
        }
    }
    return true;
}

int parse_manifest(char *s, package_t *p) {
    p->depends[0] = 0;
    const char *keys[] = {"id","version","type","source","sha256","depends"};
    char *fields[] = {p->id,p->version,p->type,p->source,p->hash,p->depends};
    const size_t caps[] = {sizeof(p->id),sizeof(p->version),sizeof(p->type),sizeof(p->source),sizeof(p->hash),sizeof(p->depends)};
    unsigned mask = 0;
    while (*s) {
        char *line = s;
        while (*s && *s != '\n' && *s != '\r') s++;
        if (*s) *s++ = 0;
        if (!*line || *line == '#') continue;
        char *v = strchr(line,'=');
        if (!v) return 1;
        *v++ = 0;
        int i = 0;
        while (i < 6 && strcmp(line,keys[i])) i++;
        if (i == 6 || (mask & (1u<<i)) || !*v || strlen(v) >= caps[i]) return 1;
        for (char *q = v; *q; q++) if (*q < 33 || *q > 126) return 1;
        strcpy(fields[i],v);
        mask |= 1u<<i;
    }
    if ((mask & 31) != 31 || !valid_dependencies(p) || !valid_id(p->id) || !valid_id(p->version) ||
        (strcmp(p->type,"bin") && strcmp(p->type,"module")) || strlen(p->hash) != 64) return 1;
    for (int i = 0; i < 64; i++) if (!strchr("0123456789abcdef",p->hash[i])) return 1;
    if (p->source[0] == '/') return strstr(p->source,"..") != NULL;
    const char *host = !strncmp(p->source,"http://",7) ? p->source+7 :
                       !strncmp(p->source,"https://",8) ? p->source+8 : NULL;
    return !host || !*host || *host == '/' || *host == ':' || strchr(host,'@');
}

int read_package(const char *path, package_t *p) {
    uint8_t *raw;
    int n = load_file(path,MAX_MANIFEST,&raw);
    if (n < 0) return 1;
    int rc = strlen((char *)raw) != (size_t)n || parse_manifest((char *)raw,p);
    free(raw);
    return rc;
}

int lookup_package(const char *base, const char *id, package_t *p) {
    char path[96];
    if (!valid_id(id)) return 1;
    snprintf(path,sizeof(path),"%s%s.kpm",base,id);
    int found=!strcmp(base,REPO) ? catalog_lookup(id,p) : 0;
    if (found<0 || (!found && (read_package(path,p) || strcmp(p->id,id)))) {
        printf("kpm: no valid manifest for %s in %s\n",id,base);
        return 1;
    }
    return 0;
}

void destination(const package_t *p, char *out) {
    snprintf(out,96,!strcmp(p->type,"bin") ? "/usr/local/bin/%s" : "/lib/modules/%s.ko",p->id);
}

int list(const char *base, const char *query) {
    int fd = open(base,O_RDONLY);
    if (fd < 0) return 1;
    struct dirent e;
    bool available=!strcmp(base,REPO);
    int i = 0, rc, count = available ? catalog_search(query) : 0;
    if (count<0) { close(fd); return 1; }
    while ((rc = readdir(fd,i++,&e)) > 0) {
        size_t n = strlen(e.name);
        if (n <= 4 || strcmp(e.name+n-4,".kpm")) continue;
        e.name[n-4] = 0;
        package_t p;
        if (*query && !strstr(e.name,query)) continue;
        if (available && catalog_lookup(e.name,&p)) continue; // published or withdrawn
        if (lookup_package(base,e.name,&p)) continue;
        printf("%s %s [%s]\n",p.id,p.version,p.type);
        count++;
    }
    close(fd);
    printf("kpm: %d package(s)\n",count);
    return rc < 0;
}
