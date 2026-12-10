#include <kpm.h>

static int record(const char *path, const package_t *p, bool create) {
    char text[MAX_MANIFEST+1];
    int n = snprintf(text,sizeof(text),"id=%s\nversion=%s\ntype=%s\nsource=%s\nsha256=%s\n",
                     p->id,p->version,p->type,p->source,p->hash);
    return n <= 0 || n >= (int)sizeof(text) || save_file(path,text,n,create);
}

int install(const char *id, bool upgrade) {
    package_t p, old;
    size_t n = strlen(id);
    if (n > 4 && !strcmp(id+n-4,".kpm")) {
        if (read_package(id,&p)) { print("kpm: invalid manifest\n"); return 1; }
    } else if (lookup_package(REPO,id,&p)) return 1;

    char dest[96], db[96];
    destination(&p,dest);
    snprintf(db,sizeof(db),DB "%s.kpm",p.id);
    uint8_t *backup = NULL, *data = NULL;
    int old_size = 0;
    if (upgrade) {
        if (lookup_package(DB,p.id,&old) || strcmp(old.type,p.type)) return 1;
        old_size = load_file(dest,MAX_PAYLOAD,&backup);
        if (old_size < 0 || !verified(&old,backup,old_size)) {
            free(backup);
            print("kpm: refusing to overwrite modified package\n");
            return 1;
        }
        if (!strcmp(old.hash,p.hash) && !strcmp(old.version,p.version)) {
            free(backup);
            print("kpm: already current\n");
            return 0;
        }
    } else if (!access(dest,F_OK) || !access(db,F_OK)) {
        print("kpm: already installed or destination occupied\n");
        return 1;
    }
    int size = fetch(&p,&data);
    if (size < 0) { free(backup); return 1; }
    int rc = save_file(dest,data,size,!upgrade);
    bool wrote = !rc;
    if (!rc) rc = chmod(dest,!strcmp(p.type,"bin") ? 0755 : 0644);
    if (!rc) rc = record(db,&p,!upgrade);
    if (rc) {
        if (upgrade) {
            if (save_file(dest,backup,old_size,false) || record(db,&old,false))
                print("kpm: rollback failed, check destination and record\n");
        } else if (wrote) unlink(dest);
        print("kpm: installation failed\n");
    } else printf("kpm: installed %s %s at %s\n",p.id,p.version,dest);
    free(data);
    free(backup);
    return rc != 0;
}
