#include <kpm.h>

// Snapshot pin is updated only after verifying the published index locally.
#define STABLE_URL "https://raw.githubusercontent.com/kyrosystems/kpm-stable/index/catalog.kpmidx"
#define STABLE_SHA "68566da36ba6404548aa2ded1943ab14333d1def7bec8320b16c860f0434ef5d"

static int usage(int rc) {
    print("kpm list | search [text] | show ID | install ID|FILE.kpm | upgrade ID|FILE.kpm\n"
          "kpm verify ID | remove ID | source | update [SHA256 | URL SHA256]\n");
    return rc;
}

int main(int argc, char **argv) {
    const char *cmd = argc > 1 ? argv[1] : "list";
    const char *id = argc > 2 ? argv[2] : "";
    if (!strcmp(cmd,"--help") || !strcmp(cmd,"-h")) return usage(0);
    if (!strcmp(cmd,"list") && argc <= 2) return list(DB,"");
    if (!strcmp(cmd,"search") && argc <= 3) return list(REPO,id);
    if (!strcmp(cmd,"source") && argc == 2) {
        print("stable " STABLE_URL "\nSHA256 " STABLE_SHA "\n");
        return 0;
    }
    if (!strcmp(cmd,"update") && argc <= 4) {
        if (geteuid()) { print("kpm: root required\n"); return 1; }
        if (argc == 2) return update_manifest(STABLE_URL,STABLE_SHA);
        if (argc == 3) return update_manifest(STABLE_URL,id);
        return update_manifest(id,argv[3]);
    }
    if (argc != 3 || !*id) return usage(2);
    if (!strcmp(cmd,"show")) {
        package_t p;
        if (lookup_package(REPO,id,&p)) return 1;
        printf("%s %s [%s]\n%s\nSHA256 %s\n",p.id,p.version,p.type,p.source,p.hash);
        if (*p.depends) printf("Depends: %s\n",p.depends);
        return 0;
    }
    if (!strcmp(cmd,"verify")) return remove_package(id,true);
    if (geteuid()) { print("kpm: root required\n"); return 1; }
    if (!strcmp(cmd,"install") || !strcmp(cmd,"upgrade")) return install(id,!strcmp(cmd,"upgrade"));
    if (!strcmp(cmd,"remove")) return remove_package(id,false);
    return usage(2);
}
