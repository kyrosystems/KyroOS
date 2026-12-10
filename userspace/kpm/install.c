#include <kpm.h>

static int record(const char *path, const package_t *p, bool create) {
    char text[MAX_MANIFEST+1];
    int n = snprintf(text,sizeof(text),"id=%s\nversion=%s\ntype=%s\nsource=%s\nsha256=%s%s%s",
                     p->id,p->version,p->type,p->source,p->hash,
                     *p->depends ? "\ndepends=" : "",p->depends);
    return n <= 0 || n >= (int)sizeof(text) || save_file(path,text,n,create);
}

static int install_one(const package_t *item, bool upgrade) {
    package_t p = *item, old;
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
        if (!strcmp(old.hash,p.hash) && !strcmp(old.version,p.version) &&
            !strcmp(old.depends,p.depends) && !strcmp(old.source,p.source)) {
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

// Keep the dependency graph on the heap. The guest has a small fixed stack.
typedef struct {
    package_t pkg;
    const char *cursor;
    bool installed;
    bool finished;
} node_t;

typedef struct {
    node_t nodes[MAX_INDEX];
    unsigned stack[MAX_INDEX], order[MAX_INDEX];
    unsigned count, length;
} plan_t;

static int resolve(plan_t *plan, const char *id) {
    node_t *root = &plan->nodes[0];
    size_t n = strlen(id);
    if (n > 4 && !strcmp(id+n-4,".kpm")) {
        if (read_package(id,&root->pkg)) { print("kpm: invalid manifest\n"); return 1; }
    } else if (lookup_package(REPO,id,&root->pkg)) return 1;
    root->cursor = root->pkg.depends;
    plan->count = 1;
    plan->stack[0] = 0;
    unsigned depth = 1;
    while (depth) {
        unsigned index = plan->stack[depth-1];
        node_t *node = &plan->nodes[index];
        char dep[49], path[96];
        int rc = next_dependency(&node->cursor,dep);
        if (rc < 0) return 1;
        if (!rc) {
            depth--;
            node->finished = true;
            if (!node->installed) plan->order[plan->length++] = index;
            continue;
        }
        unsigned j = 0;
        while (j < plan->count && strcmp(plan->nodes[j].pkg.id,dep)) j++;
        if (j < plan->count) {
            if (plan->nodes[j].finished) continue;
            printf("kpm: dependency cycle at %s\n",dep);
            return 1;
        }
        if (plan->count == MAX_INDEX) { print("kpm: dependency graph too large\n"); return 1; }
        node_t *child = &plan->nodes[j];
        snprintf(path,sizeof(path),DB "%s.kpm",dep);
        child->installed = !access(path,F_OK);
        if (lookup_package(child->installed ? DB : REPO,dep,&child->pkg)) return 1;
        // An installed dependency satisfies a name only if its payload still matches.
        if (child->installed && remove_package(dep,true)) return 1;
        child->cursor = child->pkg.depends;
        plan->stack[depth++] = plan->count++;
    }
    return 0;
}

int install(const char *id, bool upgrade) {
    plan_t *plan = calloc(1,sizeof(*plan));
    if (!plan) return 1;
    int rc = resolve(plan,id);
    unsigned done = 0;
    while (!rc && done < plan->length) {
        unsigned slot = plan->order[done];
        rc = install_one(&plan->nodes[slot].pkg,slot == 0 && upgrade);
        if (!rc) done++;
    }
    if (rc) {
        // The root is always last. Existing dependencies are never in this list.
        while (done) {
            const char *name = plan->nodes[plan->order[--done]].pkg.id;
            if (remove_package(name,false))
                printf("kpm: rollback incomplete for %s\n",name);
        }
    }
    free(plan);
    return rc;
}
