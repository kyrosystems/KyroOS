#include "kyroolib.h"
#include "version.h"

#include <account.h>
#include <monocypher/monocypher.h>

static bool parse_id(const char *text, uint32_t *id) {
    if (!*text) return false;
    uint32_t value=0;
    for (;*text;text++) {
        unsigned digit=*text-'0';
        if (digit>9 || value>(UINT32_MAX-digit)/10) return false;
        value=value*10+digit;
    }
    *id=value;
    return true;
}

// Only provision the installer's conventional home, after authentication.
// mkdir must succeed before init changes any ownership or mode.
static bool prepare_home(const char *name, const char *home, uint32_t uid, uint32_t gid) {
    if (uid != 1000 || gid != 1000 || !account_name_ok(name)) return true;
    char expected[64];
    snprintf(expected, sizeof expected, "/home/%s", name);
    if (strcmp(home, expected)) return true;
    struct stat st;
    if (!stat(home, &st))
        return S_ISDIR(st.st_mode) && st.st_uid == uid && (st.st_mode & 0100);
    if (mkdir(home)) return false;
    if (chmod(home, 0750) || chown(home, uid, gid)) {
        rmdir(home);
        return false;
    }
    return true;
}

static void read_input(char *buf, int max, bool hide) {
    int idx = 0;
    while (idx < max - 1) {
        char ch = 0;
        int n = read(0, &ch, 1);
        if (n <= 0) continue;
        if (ch == '\r' || ch == '\n') {
            print("\n");
            print_flush();
            break;
        } else if (ch == '\b' || ch == 127) {
            if (idx > 0) {
                idx--;
                if (!hide) {
                    print("\b \b");
                    print_flush();
                }
            }
        } else if (ch >= 32 && ch <= 126) {
            buf[idx++] = ch;
            if (!hide) {
                char out[2] = {ch, '\0'};
                print(out);
                print_flush();
            }
        }
    }
    buf[idx] = '\0';
}

static void print_banner(void) {
    char hname[64] = "kyroos";
    gethostname(hname, sizeof(hname));
    kyro_os_version_t ver;
    kyro_get_os_version(&ver);
    print("\n\033[1;36m============================================================\033[0m\n");
    print("\033[1;32m  ");
    print(ver.pretty_name);
    print(" (build ");
    print(ver.build);
    print(" x86_64) - ");
    print(hname);
    print("\033[0m\n");
    print("\033[1;36m============================================================\033[0m\n\n");
    print_flush();
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    // Check hostname from /etc/hostname
    int hfd = open("/etc/hostname", O_RDONLY);
    if (hfd >= 0) {
        char hbuf[64];
        int n = read(hfd, hbuf, sizeof(hbuf) - 1);
        if (n > 0) {
            hbuf[n] = '\0';
            for (int i = 0; i < n; i++) {
                if (hbuf[i] == '\r' || hbuf[i] == '\n' || hbuf[i] == ' ') {
                    hbuf[i] = '\0';
                    break;
                }
            }
            if (hbuf[0]) {
                sethostname(hbuf, strlen(hbuf));
            }
        }
        close(hfd);
    }

    print_banner();

    // Linux-style Login Loop
    while (1) {
        char user[64];
        char pass[64];
        char shadow_hash[CREDENTIAL_MAX];
        bool shadow_found=false;
        char user_shell[64] = "/bin/sh";
        char user_home[128] = "/";
        uint32_t login_uid = 0;
        uint32_t login_gid = 0;
        bool user_found = false;

        print("kyroos login: ");
        print_flush();
        read_input(user, sizeof(user), false);
        if (user[0] == '\0') continue;

        // Lookup user in /etc/passwd
        int pfd = open("/etc/passwd", O_RDONLY);
        if (pfd >= 0) {
            char pbuf[8192];
            int n = read(pfd, pbuf, sizeof(pbuf) - 1);
            close(pfd);
            if (n > 0 && pbuf[n-1]=='\n') {
                pbuf[n] = '\0';
                char *line = pbuf;
                while (line && *line) {
                    char *nl = strchr(line, '\n');
                    if (nl) *nl = '\0';
                    char *cr = strchr(line, '\r');
                    if (cr) *cr = '\0';
                    char *fields[7];
                    fields[0] = line;
                    int count = 1;
                    for (char *p = line; *p && count < 7; p++) {
                        if (*p == ':') {
                            *p = '\0';
                            fields[count++] = p + 1;
                        }
                    }
                    if (count == 7 && strcmp(fields[0], user) == 0) {
                        user_found = account_name_ok(user) && parse_id(fields[2],&login_uid) &&
                                     parse_id(fields[3],&login_gid);
                        strncpy(user_home, fields[5], sizeof(user_home) - 1);
                        user_home[sizeof(user_home) - 1] = '\0';
                        if (fields[6][0]) {
                            strncpy(user_shell, fields[6], sizeof(user_shell) - 1);
                            user_shell[sizeof(user_shell) - 1] = '\0';
                        }
                        break;
                    }
                    line = nl ? nl + 1 : NULL;
                }
            }
        }

        shadow_hash[0] = '\0';
        int sfd = open("/etc/shadow", O_RDONLY);
        if (sfd >= 0) {
            char sbuf[8192];
            int n = read(sfd, sbuf, sizeof(sbuf) - 1);
            close(sfd);
            if (n > 0 && sbuf[n-1]=='\n') {
                sbuf[n] = '\0';
                char *line = sbuf;
                while (line && *line) {
                    char *nl = strchr(line, '\n');
                    if (nl) *nl = '\0';
                    char *f1 = strchr(line, ':');
                    if (f1) {
                        *f1 = '\0';
                        if (strcmp(line, user) == 0) {
                            char *f2 = strchr(f1 + 1, ':');
                            if (f2) *f2 = '\0';
                            if (strlen(f1+1)<sizeof shadow_hash) {
                                strcpy(shadow_hash,f1+1);
                                shadow_found=true;
                            }
                            break;
                        }
                    }
                    line = nl ? nl + 1 : NULL;
                }
            }
        }

        bool allowed=user_found && shadow_found;
        if (!allowed || shadow_hash[0]) {
            bool entered=account_read_secret("Password: ",pass);
            allowed=allowed && entered && account_verify(user,shadow_hash,pass);
            crypto_wipe(pass,sizeof pass);
        }
        crypto_wipe(shadow_hash,sizeof shadow_hash);
        if (!allowed) {
            print("\033[1;31mLogin incorrect\033[0m\n\n");
            print_flush();
            sleep_ms(1000);
            continue;
        }

        if (!prepare_home(user, user_home, login_uid, login_gid)) {
            print("init: cannot prepare user home, check ownership and permissions\n");
            continue;
        }

        // Run the session in a child so init retains credentials for later logins
        print("init: starting session ");
        print(user_shell);
        print("\n");
        print_flush();
        char uid_arg[16], gid_arg[16];
        sprintf(uid_arg, "%u", login_uid);
        sprintf(gid_arg, "%u", login_gid);
        char *session_argv[] = {"/bin/session", uid_arg, gid_arg, user_home, user_shell, NULL};
        int pid = kyro_spawn(session_argv[0], session_argv, NULL);

        if (pid < 0) {
            print("\033[1;31minit: cannot execute shell!\033[0m\n");
            print_flush();
            continue;
        }

        int status = 0;
        waitpid(pid, &status, 0);

        // The session child has exited; init never dropped its credentials
        print("\n");
        print_banner();
    }

    return 0;
}
