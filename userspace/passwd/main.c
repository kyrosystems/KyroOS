#include <kyroolib.h>
#include <account.h>

int main(int argc, char **argv) {
    if (argc>2 || (argc==2 && !account_name_ok(argv[1]))) {
        print("Usage: passwd [USER] (root only)\n");
        return argc==2 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h")) ? 0 : 2;
    }
    if (geteuid()) {
        print("passwd: only root can update the protected shadow database\n");
        return 1;
    }
    const char *user=argc==2 ? argv[1] : "root";
    char credential[CREDENTIAL_MAX];
    if (!account_prompt_new(credential)) return 1;
    if (account_replace(user,credential)) {
        print("passwd: unknown user or shadow update failed\n");
        return 1;
    }
    printf("passwd: password updated for %s\n",user);
    return 0;
}
