#include <kpm.h>

static int usage(int rc) {
    print("kpm list | search [text] | show ID | install ID|FILE.kpm | upgrade ID|FILE.kpm\n"
          "kpm verify ID | remove ID | update CATALOG_OR_MANIFEST_URL SHA256\n");
    return rc;
}

int main(int argc, char **argv) {
    const char *cmd = argc > 1 ? argv[1] : "list";
    const char *id = argc > 2 ? argv[2] : "";
    if (!strcmp(cmd,"--help") || !strcmp(cmd,"-h")) return usage(0);
    if (!strcmp(cmd,"list") && argc <= 2) return list(DB,"");
    if (!strcmp(cmd,"search") && argc <= 3) return list(REPO,id);
    if (!strcmp(cmd,"update") && argc == 4) {
        if (geteuid()) { print("kpm: root required\n"); return 1; }
        return update_manifest(id,argv[3]);
    }
    if (argc != 3 || !*id) return usage(2);
    if (!strcmp(cmd,"show")) {
        package_t p;
        if (lookup_package(REPO,id,&p)) return 1;
        printf("%s %s [%s]\n%s\nSHA256 %s\n",p.id,p.version,p.type,p.source,p.hash);
        return 0;
    }
    if (!strcmp(cmd,"verify")) return remove_package(id,true);
    if (geteuid()) { print("kpm: root required\n"); return 1; }
    if (!strcmp(cmd,"install") || !strcmp(cmd,"upgrade")) return install(id,!strcmp(cmd,"upgrade"));
    if (!strcmp(cmd,"remove")) return remove_package(id,false);
    return usage(2);
}
