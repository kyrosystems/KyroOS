#include <kpm.h>

int remove_package(const char *id, bool verify_only) {
    package_t p;
    if (lookup_package(DB,id,&p)) return 1;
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
