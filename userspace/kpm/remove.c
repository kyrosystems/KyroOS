#include <kpm.h>

// Fail closed if an installed record cannot be inspected.
static int check_dependents(const char *id) {
    int fd = open(DB,O_RDONLY);
    if (fd < 0) return 1;
    struct dirent entry;
    int i = 0, rc;
    while ((rc = readdir(fd,i++,&entry)) > 0) {
        size_t n = strlen(entry.name);
        if (n <= 4 || strcmp(entry.name+n-4,".kpm")) continue;
        entry.name[n-4] = 0;
        package_t p;
        if (lookup_package(DB,entry.name,&p)) break;
        char dep[49];
        const char *cursor = p.depends;
        while (next_dependency(&cursor,dep) > 0) {
            if (!strcmp(dep,id)) {
                printf("kpm: %s is required by %s\n",id,p.id);
                close(fd);
                return 1;
            }
        }
    }
    close(fd);
    if (rc) print("kpm: cannot check installed dependencies\n");
    return rc != 0;
}

int remove_package(const char *id, bool verify_only) {
    package_t p;
    if (lookup_package(DB,id,&p)) return 1;
    if (!verify_only && check_dependents(id)) return 1;
    char dest[96], db[96];
    destination(&p,dest);
    snprintf(db,sizeof(db),DB "%s.kpm",id);
    uint8_t *data;
    int n = load_file(dest,MAX_PAYLOAD,&data);
    if (n < 0 || !verified(&p,data,n)) {
        free(data);
        print("kpm: missing or modified file, leaving record intact\n");
        return 1;
    }
    if (!verify_only) {
        if (unlink(dest)) { free(data); return 1; }
        if (unlink(db)) {
            if (save_file(dest,data,n,true) || chmod(dest,!strcmp(p.type,"bin") ? 0755 : 0644))
                print("kpm: rollback failed\n");
            free(data);
            return 1;
        }
    }
    free(data);
    printf("kpm: %s %s\n",verify_only ? "verified" : "removed",id);
    return 0;
}
