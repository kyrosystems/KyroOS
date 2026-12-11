#include "kyroolib.h"
#include <shell_test.h>
#include <errno.h>
#include <version.h>

#define MAX_LINE 512
#define MAX_ARGS 32
#define MAX_WINDOWS 8

static char current_hostname[64] = "kyroos";

typedef struct {
    int id;
    char name[32];
    char cwd[256];
    bool active;
} shell_window_t;

static shell_window_t windows[MAX_WINDOWS];
static int active_win = 0;

static void win_save_cwd(void) {
    char cur[256];
    if (getcwd(cur, sizeof(cur)) == 0 && cur[0]) {
        strncpy(windows[active_win].cwd, cur, sizeof(windows[active_win].cwd) - 1);
        windows[active_win].cwd[sizeof(windows[active_win].cwd) - 1] = '\0';
    }
}

static void win_show_status(void) {
    print("\033[44;37m [KyroOS Tmux] ");
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].active) continue;
        if (i == active_win) {
            printf("\033[42;30m %d:%s* \033[44;37m", i, windows[i].name);
        } else {
            printf(" %d:%s ", i, windows[i].name);
        }
    }
    print(" (Ctrl+B then c/n/p/0-7 or 'win') \033[0m\n");
    print_flush();
}

static void win_init(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        windows[i].id = i;
        windows[i].name[0] = '\0';
        windows[i].cwd[0] = '/';
        windows[i].cwd[1] = '\0';
        windows[i].active = false;
    }
    windows[0].active = true;
    strncpy(windows[0].name, "sh", sizeof(windows[0].name) - 1);
    windows[0].name[sizeof(windows[0].name) - 1] = '\0';
    active_win = 0;
}

static void win_switch(int target) {
    if (target < 0 || target >= MAX_WINDOWS || !windows[target].active) {
        printf("sh: window %d not active\n", target);
        print_flush();
        return;
    }
    win_save_cwd();
    active_win = target;
    chdir(windows[active_win].cwd);
    win_show_status();
}

static void win_next(void) {
    for (int i = 1; i <= MAX_WINDOWS; i++) {
        int idx = (active_win + i) % MAX_WINDOWS;
        if (windows[idx].active) {
            win_switch(idx);
            return;
        }
    }
}

static void win_prev(void) {
    for (int i = 1; i <= MAX_WINDOWS; i++) {
        int idx = (active_win - i + MAX_WINDOWS) % MAX_WINDOWS;
        if (windows[idx].active) {
            win_switch(idx);
            return;
        }
    }
}

static void win_new(const char *name) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].active) {
            windows[i].active = true;
            if (name && name[0]) {
                strncpy(windows[i].name, name, sizeof(windows[i].name) - 1);
                windows[i].name[sizeof(windows[i].name) - 1] = '\0';
            } else {
                snprintf(windows[i].name, sizeof(windows[i].name), "sh-%d", i);
            }
            char cur[256];
            if (getcwd(cur, sizeof(cur)) == 0 && cur[0]) {
                strncpy(windows[i].cwd, cur, sizeof(windows[i].cwd) - 1);
            } else {
                strncpy(windows[i].cwd, "/", sizeof(windows[i].cwd) - 1);
            }
            windows[i].cwd[sizeof(windows[i].cwd) - 1] = '\0';
            win_switch(i);
            return;
        }
    }
    print("sh: maximum window limit reached (8 windows)\n");
    print_flush();
}

static void win_close(int target) {
    if (target < 0 || target >= MAX_WINDOWS || !windows[target].active) return;
    int count = 0;
    for (int i = 0; i < MAX_WINDOWS; i++) if (windows[i].active) count++;
    if (count <= 1) {
        print("sh: cannot close the only active window\n");
        print_flush();
        return;
    }
    windows[target].active = false;
    if (target == active_win) {
        win_next();
    } else {
        win_show_status();
    }
}

static char cmd_history[32][MAX_LINE];
static int cmd_history_count = 0;

static void read_line(char *buf, int max_len) {
    int len = 0;
    int pos = 0;
    int history_idx = -1;

    if (!buf || max_len <= 0) return;
    buf[0] = '\0';

    while (1) {
        char ch = 0;
        int n = read(0, &ch, 1);
        if (n <= 0) continue;

        // Ctrl+C (SIGINT): Cancel current command line and start fresh
        if (ch == 3) {
            print("^C\n");
            print_flush();
            buf[0] = '\0';
            return;
        }

        // Ctrl+D (EOF): Exit if line is empty
        if (ch == 4) {
            if (len == 0) {
                strncpy(buf, "exit", max_len - 1);
                buf[max_len - 1] = '\0';
                print("exit\n");
                print_flush();
                return;
            }
            continue;
        }

        // Ctrl+A: Move to beginning of line (Home)
        if (ch == 1) {
            if (pos > 0) {
                char mc[16];
                snprintf(mc, sizeof(mc), "\033[%dD", pos);
                print(mc);
                print_flush();
                pos = 0;
            }
            continue;
        }

        // Ctrl+E: Move to end of line (End)
        if (ch == 5) {
            if (pos < len) {
                char mc[16];
                snprintf(mc, sizeof(mc), "\033[%dC", len - pos);
                print(mc);
                print_flush();
                pos = len;
            }
            continue;
        }

        // Ctrl+U: Erase entire line
        if (ch == 21) {
            if (pos > 0) {
                char mc[16];
                snprintf(mc, sizeof(mc), "\033[%dD", pos);
                print(mc);
            }
            print("\033[K");
            print_flush();
            len = 0;
            pos = 0;
            buf[0] = '\0';
            continue;
        }

        // Ctrl+K: Kill from cursor to end of line
        if (ch == 11) {
            print("\033[K");
            print_flush();
            len = pos;
            buf[len] = '\0';
            continue;
        }

        if (ch == 2) { // Ctrl+B (tmux hotkey prefix)
            print("\033[7m[TMUX]\033[0m");
            print_flush();
            char action = 0;
            while (read(0, &action, 1) <= 0);
            print("\b\b\b\b\b\b      \b\b\b\b\b\b");
            print_flush();
            if (action == 'c' || action == 'C') {
                print("\n");
                win_new(NULL);
                buf[0] = '\0';
                return;
            } else if (action == 'n' || action == 'N') {
                print("\n");
                win_next();
                buf[0] = '\0';
                return;
            } else if (action == 'p' || action == 'P') {
                print("\n");
                win_prev();
                buf[0] = '\0';
                return;
            } else if (action >= '0' && action <= '7') {
                print("\n");
                win_switch(action - '0');
                buf[0] = '\0';
                return;
            } else if (action == 'x' || action == 'X' || action == '&') {
                print("\n");
                win_close(active_win);
                buf[0] = '\0';
                return;
            } else if (action == 'w' || action == 'l') {
                print("\n");
                win_show_status();
            }
            continue;
        }

        // VT100 / ANSI Escape Sequences (Arrows, Home, End, Delete)
        if (ch == 27) {
            char seq[3];
            int n1 = read(0, &seq[0], 1);
            if (n1 <= 0) continue;
            if (seq[0] == '[') {
                int n2 = read(0, &seq[1], 1);
                if (n2 <= 0) continue;

                if (seq[1] == 'D') { // Left Arrow
                    if (pos > 0) {
                        pos--;
                        print("\033[D");
                        print_flush();
                    }
                } else if (seq[1] == 'C') { // Right Arrow
                    if (pos < len) {
                        pos++;
                        print("\033[C");
                        print_flush();
                    }
                } else if (seq[1] == 'H') { // Home
                    if (pos > 0) {
                        char mc[16];
                        snprintf(mc, sizeof(mc), "\033[%dD", pos);
                        print(mc);
                        print_flush();
                        pos = 0;
                    }
                } else if (seq[1] == 'F') { // End
                    if (pos < len) {
                        char mc[16];
                        snprintf(mc, sizeof(mc), "\033[%dC", len - pos);
                        print(mc);
                        print_flush();
                        pos = len;
                    }
                } else if (seq[1] == 'A') { // Up Arrow (History Prev)
                    if (cmd_history_count > 0) {
                        if (history_idx == -1) history_idx = cmd_history_count - 1;
                        else if (history_idx > 0) history_idx--;

                        if (pos > 0) {
                            char mc[16];
                            snprintf(mc, sizeof(mc), "\033[%dD", pos);
                            print(mc);
                        }
                        print("\033[K");
                        strncpy(buf, cmd_history[history_idx], max_len - 1);
                        buf[max_len - 1] = '\0';
                        len = strlen(buf);
                        pos = len;
                        print(buf);
                        print_flush();
                    }
                } else if (seq[1] == 'B') { // Down Arrow (History Next)
                    if (history_idx >= 0) {
                        history_idx++;
                        if (pos > 0) {
                            char mc[16];
                            snprintf(mc, sizeof(mc), "\033[%dD", pos);
                            print(mc);
                        }
                        print("\033[K");
                        if (history_idx >= cmd_history_count) {
                            history_idx = -1;
                            len = 0;
                            pos = 0;
                            buf[0] = '\0';
                        } else {
                            strncpy(buf, cmd_history[history_idx], max_len - 1);
                            buf[max_len - 1] = '\0';
                            len = strlen(buf);
                            pos = len;
                            print(buf);
                        }
                        print_flush();
                    }
                } else if (seq[1] >= '0' && seq[1] <= '9') { // CSI <n>~ (e.g. Delete \033[3~, Insert, PgUp, PgDn)
                    char tilde = 0;
                    if (read(0, &tilde, 1) > 0 && seq[1] == '3' && tilde == '~' && pos < len) {
                        memmove(buf + pos, buf + pos + 1, len - pos);
                        len--;
                        buf[len] = '\0';
                        print(buf + pos);
                        print(" \033[K");
                        char mc[16];
                        snprintf(mc, sizeof(mc), "\033[%dD", len - pos + 1);
                        print(mc);
                        print_flush();
                    }
                }
            }
            continue;
        }

        // Enter: Commit command line
        if (ch == '\r' || ch == '\n') {
            print("\n");
            print_flush();
            buf[len] = '\0';
            // Save to history
            if (len > 0) {
                if (cmd_history_count == 0 || strcmp(cmd_history[cmd_history_count - 1], buf) != 0) {
                    if (cmd_history_count < 32) {
                        strncpy(cmd_history[cmd_history_count], buf, sizeof(cmd_history[0]) - 1);
                        cmd_history[cmd_history_count][sizeof(cmd_history[0]) - 1] = '\0';
                        cmd_history_count++;
                    } else {
                        memmove(&cmd_history[0], &cmd_history[1], sizeof(cmd_history[0]) * 31);
                        strncpy(cmd_history[31], buf, sizeof(cmd_history[0]) - 1);
                        cmd_history[31][sizeof(cmd_history[0]) - 1] = '\0';
                    }
                }
            }
            break;
        }

        // Backspace: Delete character before cursor
        if (ch == '\b' || ch == 127) {
            if (pos > 0) {
                memmove(buf + pos - 1, buf + pos, len - pos + 1);
                pos--;
                len--;
                print("\033[D");
                print(buf + pos);
                print(" \033[K");
                char mc[16];
                snprintf(mc, sizeof(mc), "\033[%dD", len - pos + 1);
                print(mc);
                print_flush();
            }
            continue;
        }

        // Regular printable character
        if (ch >= 32 && ch <= 126) {
            if (len < max_len - 1) {
                memmove(buf + pos + 1, buf + pos, len - pos + 1);
                buf[pos] = ch;
                pos++;
                len++;
                buf[len] = '\0';

                char out[2] = {ch, '\0'};
                print(out);
                if (pos < len) {
                    print(buf + pos);
                    print("\033[K");
                    char mc[16];
                    snprintf(mc, sizeof(mc), "\033[%dD", len - pos);
                    print(mc);
                }
                print_flush();
            }
        }
    }
    buf[len] = '\0';
}

#define DEFAULT_PATH "/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin"
#define MAX_VARIABLES 48
typedef struct {
    char key[40], value[MAX_LINE];
    int depth;
    bool exported, has_value;
} shell_var_t;
static shell_var_t vars[MAX_VARIABLES] = {{"PATH", DEFAULT_PATH, 0, true, true}};
static int nvars = 1, last_status, nargs, function_depth;
static char **args;

static int namechar(char c, bool digit) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           c == '_' || (digit && c >= '0' && c <= '9');
}

// Declarations append a binding. Removing one preserves their nesting order.
static int find_var(const char *key, size_t len, bool environment) {
    for (int i = nvars - 1; i >= 0; i--) {
        if (environment && (!vars[i].exported || !vars[i].has_value)) continue;
        if (strlen(vars[i].key) == len && !strncmp(vars[i].key,key,len)) return i;
    }
    return -1;
}

static void remove_var(int i) {
    nvars--;
    memmove(vars+i, vars+i+1, (size_t)(nvars-i) * sizeof(*vars));
}

static int bind_var(const char *s, bool exported, bool local) {
    size_t n = 0;
    while (namechar(s[n], n != 0)) n++;
    const bool value = s[n] == '=';
    if (!n || n >= sizeof(vars[0].key) || (!value && (!local || s[n])) ||
        (value && strlen(s+n+1) >= MAX_LINE)) return 2;
    int i = find_var(s,n,false);
    if (i < 0 || (local && vars[i].depth != function_depth)) {
        if (nvars == MAX_VARIABLES) return 2;
        bool inherited_export = i >= 0 && vars[i].exported;
        i = nvars++;
        shell_var_t *v = &vars[i];
        memcpy(v->key,s,n);
        v->key[n] = 0;
        v->value[0] = 0;
        v->depth = local ? function_depth : 0;
        v->exported = inherited_export;
        v->has_value = false;
    }
    if (exported) vars[i].exported = true;
    if (value) {
        strcpy(vars[i].value,s+n+1);
        vars[i].has_value = true;
    }
    return 0;
}

static int assign(const char *s, bool exported) {
    return bind_var(s,exported,false);
}

static bool export_visible(int i) {
    return vars[i].exported && vars[i].has_value &&
           (!function_depth || find_var(vars[i].key,strlen(vars[i].key),true) == i);
}

static const char *lookup(const char *key) {
    static char num[24];
    if (!strcmp(key,"?") || !strcmp(key,"#") || !strcmp(key,"$")) {
        int value = *key == '?' ? last_status : *key == '#' ? (nargs ? nargs-1 : 0) : (int)getpid();
        snprintf(num,sizeof(num),"%d",value);
        return num;
    }
    if (key[0] >= '0' && key[0] <= '9' && !key[1])
        return key[0]-'0' < nargs ? args[key[0]-'0'] : "";
    int i = find_var(key,strlen(key),false);
    return i < 0 ? "" : vars[i].value;
}

static int spawn_path(char **argv, bool replace) {
    static char storage[32][256];
    char *env[33] = {0};
    int count = 0;
    for (int i = 0; i < nvars; i++) {
        if (!export_visible(i)) continue;
        if (count == 32 || strlen(vars[i].key)+strlen(vars[i].value)+2 > sizeof(storage[0])) {
            print("sh: environment too large\n");
            return -1;
        }
        snprintf(storage[count],sizeof(storage[0]),"%s=%s",vars[i].key,vars[i].value);
        env[count] = storage[count];
        count++;
    }
    if (strchr(argv[0], '/')) return replace ? execve(argv[0],argv,env) : kyro_spawn(argv[0],argv,env);
    const char *p = lookup("PATH");
    while (*p) {
        const char *end = strchr(p, ':');
        size_t n = end ? (size_t)(end-p) : strlen(p);
        char path[256];
        if (n && n + strlen(argv[0]) + 2 <= sizeof(path)) {
            memcpy(path,p,n);
            path[n] = '/';
            strcpy(path+n+1,argv[0]);
            if (access(path,X_OK) == 0) {
                int pid = replace ? execve(path,argv,env) : kyro_spawn(path,argv,env);
                if (pid >= 0) return pid;
            }
        }
        if (!end) break;
        p = end+1;
    }
    return -1;
}

static int run_command_line(char *line);
static int expansion_status;

static int wait_command(int pid) {
    int status, rc;
    do rc = waitpid(pid,&status,0); while (rc < 0 && errno == EINTR);
    if (rc < 0) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (status & 127);
}

// Each substitution has its own quoting context. The outer parser must skip
// inner redirects, pipes, comments and list separators before splitting.
static const char *sub_end(const char *p, unsigned depth) {
    if (depth > 8) return NULL;
    char quote = 0;
    for (; *p; p++) {
        if (*p == '\\' && quote != '\'' && p[1]) { p++; continue; }
        if (*p == quote) { quote = 0; continue; }
        if (*p == '$' && p[1] == '(' && quote != '\'') {
            p = sub_end(p+2,depth+1);
            if (!p) return NULL;
        } else if (!quote && (*p == '\'' || *p == '"')) quote = *p;
        else if (!quote && *p == ')') return p;
    }
    return NULL;
}

static int capture(const char *cmd, size_t len, char *out, size_t cap) {
    int fds[2];
    if (len >= MAX_LINE || !cap || pipe(fds)) return -1;
    print_flush();
    int pid = fork();
    if (!pid) {
        close(fds[0]);
        if (fds[1] != 1) {
            if (dup2(fds[1],1)<0) exit(1);
            close(fds[1]);
        }
        char line[MAX_LINE];
        memcpy(line,cmd,len);
        line[len] = 0;
        exit(run_command_line(line));
        __builtin_unreachable();
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); return -1; }

    // Drain even oversized output, otherwise a full pipe can prevent exit.
    // Count pending newlines separately so trailing ones use no word space.
    size_t used = 0, pending = 0;
    bool bad = false;
    char block[256];
    for (;;) {
        int n = read(fds[0],block,sizeof(block));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) bad = true;
        if (n <= 0) break;
        for (int i=0; i<n && !bad; i++) {
            if (block[i] == '\n') { if (pending < cap) pending++; continue; }
            if (!block[i] || used+pending+1 >= cap) { bad = true; break; }
            memset(out+used,'\n',pending);
            used += pending;
            pending = 0;
            out[used++] = block[i];
        }
    }
    close(fds[0]);
    expansion_status = wait_command(pid);
    return bad ? -1 : (int)used;
}

// Parse expansions into separate storage so values never become shell operators.
static int parse_args(char *line, char **argv, char **in, char **out, int *append, char *words) {
    int argc = 0, op = 0;
    expansion_status = 0;
    size_t used = 0;
    *in = *out = NULL;
    *append = 0;
    const char *p = line;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#') break;
        if (*p == '<' || *p == '>') {
            if (op) goto syntax;
            op = *p++;
            if (op == '>') { *append = *p == '>'; if (*append) p++; }
            continue;
        }
        // A standalone "$@" preserves empty arguments and word boundaries.
        if (!op && !strncmp(p,"\"$@\"",4) && (!p[4] || strchr(" \t<>",p[4]))) {
            for (int i=1; i<nargs; i++) {
                size_t n = strlen(args[i])+1;
                if (argc >= MAX_ARGS-1 || used+n > MAX_LINE) goto syntax;
                argv[argc++] = words+used;
                memcpy(words+used,args[i],n);
                used += n;
            }
            p += 4;
            continue;
        }
        char quote = 0;
        char *start = words + used;
        while (*p) {
            char c = *p;
            if (!quote && (c == ' ' || c == '\t' || c == '<' || c == '>')) break;
            p++;
            if (c == quote) { quote = 0; continue; }
            if (!quote && (c == '\'' || c == '"')) { quote = c; continue; }
            if (c == '\\' && quote != '\'') {
                if (!*p) goto syntax;
                c = *p++;
            } else if (c == '$' && quote != '\'' && *p) {
                if (*p == '(') {
                    const char *end = sub_end(p+1,1);
                    if (!end) goto syntax;
                    int n = capture(p+1,end-p-1,words+used,MAX_LINE-used);
                    if (n < 0) goto syntax;
                    used += n;
                    p = end+1;
                    continue;
                }
                bool braces = *p == '{';
                if (braces) p++;
                const char *k = p;
                if (*p && strchr("?#$0123456789",*p)) p++;
                else while (namechar(*p,true)) p++;
                size_t len = p-k;
                if (braces && *p++ != '}') goto syntax;
                if (len >= 40 || (!len && braces)) goto syntax;
                if (len) {
                    char key[40];
                    memcpy(key,k,len); key[len] = 0;
                    const char *v = lookup(key);
                    if (used + strlen(v) >= MAX_LINE) goto syntax;
                    strcpy(words+used,v);
                    used += strlen(v);
                    continue;
                }
            }
            if (used+1 >= MAX_LINE) goto syntax;
            words[used++] = c;
        }
        if (quote || used >= MAX_LINE) goto syntax;
        words[used++] = 0;
        if (op == '<') *in = start;
        else if (op == '>') *out = start;
        else {
            if (argc >= MAX_ARGS-1) goto syntax;
            argv[argc++] = start;
        }
        op = 0;
    }
    if (op) goto syntax;
    argv[argc] = NULL;
    return argc;
syntax:
    print("sh: syntax error or command too long\n");
    return -1;
}

static void get_username(uint32_t uid, char *out, size_t out_len) {
    if (uid == 0) {
        strncpy(out, "root", out_len - 1);
        out[out_len - 1] = '\0';
        return;
    }
    int fd = open("/etc/passwd", O_RDONLY);
    if (fd >= 0) {
        char buf[2048];
        int n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            buf[n] = '\0';
            char *line = buf;
            while (line && *line) {
                char *nl = strchr(line, '\n');
                if (nl) *nl = '\0';
                char *f1 = strchr(line, ':');
                if (f1) {
                    *f1 = '\0';
                    char *f2 = strchr(f1 + 1, ':');
                    if (f2) {
                        uint32_t u = (uint32_t)atoi(f2 + 1);
                        if (u == uid) {
                            strncpy(out, line, out_len - 1);
                            out[out_len - 1] = '\0';
                            return;
                        }
                    }
                }
                line = nl ? nl + 1 : NULL;
            }
        }
    }
    snprintf(out, out_len, "user%u", uid);
}

#define MAX_FUNCTIONS 24
#define MAX_BODY 8192
#define MAX_CALL_DEPTH 8

// A source command can redefine a function during its own invocation. Keep
// the previous text alive until the last active invocation has returned.
typedef struct {
    unsigned refs;
    char text[MAX_BODY];
} function_body_t;

typedef struct {
    char name[40];
    function_body_t *body;
} function_t;

typedef struct { bool pending; int status; } return_state_t;
static function_t functions[MAX_FUNCTIONS];
static int nfunctions, source_depth;
static return_state_t *return_target;
static int run_file(const char *path, bool sourced);
static int run_script(int fd, const char *text, bool allow_return);

static function_t *find_function(const char *name) {
    for (int i=0; i<nfunctions; i++)
        if (!strcmp(functions[i].name,name)) return &functions[i];
    return NULL;
}

static void drop_body(function_body_t *body) {
    if (body && !--body->refs) free(body);
}

static int call_function(function_body_t *body, int argc, char **argv) {
    if (function_depth >= MAX_CALL_DEPTH) {
        print("sh: function nesting limit\n");
        return 2;
    }
    char **saved = args;
    int count = nargs;
    // The parser owns this vector until execute_command_ex returns. Shift
    // may mutate the vector but never the caller's positional parameters.
    argv[0] = count ? saved[0] : "sh";
    args = argv;
    nargs = argc;
    body->refs++;
    function_depth++;
    int rc = run_script(-1,body->text,true);
    for (int i = nvars-1; i >= 0; i--)
        if (vars[i].depth == function_depth) remove_var(i);
    function_depth--;
    drop_body(body);
    args = saved;
    nargs = count;
    return rc;
}

static int execute_command_ex(int argc, char *argv[], char *redir_in, char *redir_out, int append_out, bool stage) {
    if (argc <= 0 || !argv[0]) return 0;

    // Builtin exit handles directly before setting up redirections
    if (strcmp(argv[0], "exit") == 0) {
        int code = (argc > 1) ? atoi(argv[1]) : last_status;
        exit(code);
    }

    // Handle I/O redirection for both builtins and external binaries
    int orig_stdin = -1;
    int orig_stdout = -1;

    if (redir_in) {
        int ifd = open(redir_in, O_RDONLY);
        if (ifd < 0) {
            printf("sh: cannot open input file '%s'\n", redir_in);
            print_flush();
            return 1;
        }
        orig_stdin = fcntl(0,F_DUPFD_CLOEXEC,3);
        if (orig_stdin < 0) {
            close(ifd);
            print("sh: too many open files\n");
            print_flush();
            return 1;
        }
        dup2(ifd, 0);
        close(ifd);
    }

    if (redir_out) {
        int flags = O_WRONLY | O_CREAT | (append_out ? O_APPEND : O_TRUNC);
        int ofd = open(redir_out, flags);
        if (ofd < 0) {
            printf("sh: cannot open output file '%s'\n", redir_out);
            print_flush();
            if (orig_stdin >= 0) { dup2(orig_stdin, 0); close(orig_stdin); }
            return 1;
        }
        orig_stdout = fcntl(1,F_DUPFD_CLOEXEC,3);
        if (orig_stdout < 0) {
            close(ofd);
            if (orig_stdin >= 0) { dup2(orig_stdin, 0); close(orig_stdin); }
            print("sh: too many open files\n");
            print_flush();
            return 1;
        }
        print_flush();
        dup2(ofd, 1);
        close(ofd);
    }

    int ret = 0;
    bool handled = true;

    function_t *fn = find_function(argv[0]);
    if (!strcmp(argv[0],"return")) {
        int64_t status = last_status;
        if (!return_target) {
            print("sh: return outside a function or sourced file\n");
            ret = 2;
        } else {
            if (argc > 2 || (argc == 2 && test_number(argv[1], &status))) {
                print("sh: return expects one integer status\n");
                status = 2;
            }
            return_target->pending = true;
            return_target->status = ret = (unsigned)status & 255;
        }
    } else if (fn) {
        ret = call_function(fn->body,argc,argv);
    } else if (!strcmp(argv[0],"[")) {
        ret = argc < 2 || strcmp(argv[argc-1],"]") ? 2 : shell_test(argc-2,argv+1);
    } else if (!strcmp(argv[0],"test")) {
        ret = shell_test(argc-1,argv+1);
    } else if (!strcmp(argv[0],"source") || !strcmp(argv[0],".")) {
        ret = argc == 2 ? run_file(argv[1],true) : 2;
    } else if (argc == 1 && strchr(argv[0], '=')) {
        ret = assign(argv[0],false);
        if (!ret) ret = expansion_status;
    } else if (!strcmp(argv[0],"shift")) {
        int64_t count = 1;
        if (argc > 2 || (argc == 2 && test_number(argv[1],&count)) || count < 0) ret = 2;
        else if (count > (nargs ? nargs-1 : 0)) ret = 1;
        else if (count) {
            nargs -= count;
            for (int i=1; i<nargs; i++) args[i] = args[i+count];
            args[nargs] = NULL;
        }
    } else if (!strcmp(argv[0],"export")) {
        for (int i = 1; i < argc; i++) {
            if (strchr(argv[i],'=')) {
                if (assign(argv[i],true)) ret = 2;
            } else {
                char pair[MAX_LINE];
                int n = snprintf(pair,sizeof(pair),"%s=%s",argv[i],lookup(argv[i]));
                if (n<0 || n >= (int)sizeof(pair) || assign(pair,true)) ret = 2;
            }
        }
    } else if (!strcmp(argv[0],"local")) {
        if (!function_depth) {
            print("sh: local requires a function\n");
            ret = 1;
        } else if (argc == 1) {
            for (int i = 0; i < nvars; i++)
                if (vars[i].depth == function_depth) printf("%s%s%s\n",vars[i].key,
                    vars[i].has_value ? "=" : "",vars[i].value);
        } else {
            for (int i = 1; i < argc; i++)
                if (bind_var(argv[i],false,true)) {
                    printf("sh: local: cannot declare '%s'\n",argv[i]);
                    ret = 1;
                }
        }
    } else if (!strcmp(argv[0],"unset")) {
        for (int i = 1; i < argc; i++) {
            int j = find_var(argv[i],strlen(argv[i]),false);
            if (j < 0) continue;
            if (function_depth && vars[j].depth == function_depth) {
                vars[j].value[0] = 0;
                vars[j].exported = vars[j].has_value = false;
            } else {
                remove_var(j);
            }
        }
    } else if (!strcmp(argv[0],"env") && argc == 1) {
        for (int i = 0; i < nvars; i++)
            if (export_visible(i)) printf("%s=%s\n",vars[i].key,vars[i].value);
    } else if (strcmp(argv[0], "cd") == 0) {
        const char *target = (argc > 1) ? argv[1] : "/";
        if (chdir(target) != 0) {
            printf("sh: cd: %s: No such directory\n", target);
            print_flush();
            ret = 1;
        } else {
            win_save_cwd();
        }
    } else if (strcmp(argv[0], "..") == 0) {
        if (chdir("..") != 0) {
            printf("sh: cd: ..: No such directory\n");
            print_flush();
            ret = 1;
        } else {
            win_save_cwd();
        }
    } else if (strcmp(argv[0], "pwd") == 0) {
        char cwd[256];
        if (getcwd(cwd, sizeof(cwd)) == 0) {
            printf("%s\n", cwd);
        } else {
            print("/\n");
        }
        print_flush();
    } else if (strcmp(argv[0], "clear") == 0) {
        print("\033[2J\033[H");
        print_flush();
    } else if (strcmp(argv[0], "echo") == 0) {
        for (int i = 1; i < argc; i++) {
            printf("%s%s", argv[i], (i == argc - 1) ? "" : " ");
        }
        print("\n");
        print_flush();
    } else if (strcmp(argv[0], "version") == 0) {
        print(KYROOS_VERSION_STRING " (KyroOS Shell)\n");
        print_flush();
    } else if (strcmp(argv[0], "win") == 0 || strcmp(argv[0], "tab") == 0 || strcmp(argv[0], "tmux") == 0) {
        if (argc == 1 || strcmp(argv[1], "list") == 0) {
            print("Active Shell Windows (Tmux):\n");
            for (int i = 0; i < MAX_WINDOWS; i++) {
                if (windows[i].active) {
                    printf("  [%d] %-10s %s (dir: %s)\n", i, windows[i].name,
                           (i == active_win) ? "* (active)" : "", windows[i].cwd);
                }
            }
            print("\nUsage:\n");
            print("  win new [name]    Create and switch to new window\n");
            print("  win next / prev   Switch to next or previous window\n");
            print("  win <0..7>        Switch to specific window index\n");
            print("  win close [0..7]  Close window\n");
            print("  win rename <name> Rename current window\n");
            print("Hotkeys: Ctrl+B then c (create), n (next), p (prev), 0-7 (switch), x (close)\n");
            print_flush();
        } else if (strcmp(argv[1], "new") == 0 || strcmp(argv[1], "new-window") == 0) {
            const char *name = (argc > 2) ? argv[2] : NULL;
            win_new(name);
        } else if (strcmp(argv[1], "next") == 0 || strcmp(argv[1], "n") == 0) {
            win_next();
        } else if (strcmp(argv[1], "prev") == 0 || strcmp(argv[1], "p") == 0) {
            win_prev();
        } else if (strcmp(argv[1], "close") == 0 || strcmp(argv[1], "kill") == 0) {
            int target = (argc > 2) ? atoi(argv[2]) : active_win;
            win_close(target);
        } else if (strcmp(argv[1], "rename") == 0 && argc > 2) {
            strncpy(windows[active_win].name, argv[2], sizeof(windows[active_win].name) - 1);
            windows[active_win].name[sizeof(windows[active_win].name) - 1] = '\0';
            win_show_status();
        } else if (argv[1][0] >= '0' && argv[1][0] <= '7') {
            win_switch(atoi(argv[1]));
        }
    } else if (strcmp(argv[0], "help") == 0) {
        print("KyroOS Shell Builtins:\n");
        print("  cd [dir]       Change current working directory\n");
        print("  pwd            Show current working directory\n");
        print("  echo [text...] Print arguments to stdout\n");
        print("  clear          Clear the console screen\n");
        print("  version        Display system version\n");
        print("  win / tab      Tmux-style multi-window manager (tabs, multiplexer)\n");
        print("  help           Display this help guide\n");
        print("  source file    Read commands and functions into this shell\n");
        print("  local NAME[=value]...  Declare function variables\n");
        print("  return [code]  Leave a function or a sourced file\n");
        print("  exit [code]    Exit the current shell\n");
        print("Hotkeys: Ctrl+B then c (new), n (next), p (prev), 0-7 (switch), x (close)\n");
        print("\nAvailable Userspace Utilities in /bin:\n");
        print("  ls, cat, edit, nano, mkdir, rm, cp, mv, touch, df, du, lsblk\n");
        print("  ps, free, sysmon, lspci, kyrofetch, 3d, ifconfig, ping, curl, wget\n");
        print("  gears, vkcube, useradd, userdel, chmod, chown\n");
        print("  insmod, rmmod, lsmod, installer\n");
        print_flush();
    } else {
        handled = false;
    }

    if (!handled) {
        // Check for trailing & background job execution
        bool background = false;
        if (argc > 0 && strcmp(argv[argc - 1], "&") == 0) {
            background = true;
            argv[argc - 1] = NULL;
            argc--;
        }

        if (argc > 0) {
            int pid = spawn_path(argv,stage && !background);
            if (pid < 0) {
                printf("sh: %s: command not found\n", argv[0]);
                print_flush();
                ret = 127;
            } else if (background) {
                printf("[job] process %d running in background\n", pid);
                print_flush();
                ret = 0;
            } else ret = wait_command(pid);
        }
    }

    // Restore redirection
    if (orig_stdin >= 0) {
        dup2(orig_stdin, 0);
        close(orig_stdin);
    }
    if (orig_stdout >= 0) {
        print_flush();
        dup2(orig_stdout, 1);
        close(orig_stdout);
    }

    return ret;
}

static char *operator_at(char *p, bool list) {
    char quote = 0;
    for (; *p; p++) {
        if (*p == '\\' && quote != '\'' && p[1]) { p++; continue; }
        if (*p == quote) { quote = 0; continue; }
        if (*p == '$' && p[1] == '(' && quote != '\'') {
            p = (char *)sub_end(p+2,1);
            if (!p) return NULL;
            continue;
        }
        if (quote) continue;
        if (*p == '"' || *p == '\'') { quote = *p; continue; }
        if (list && (*p == ';' || (*p == '&' && p[1] == '&') || (*p == '|' && p[1] == '|'))) return p;
        if (!list && *p == '|') return p;
    }
    return NULL;
}

static int run_pipeline(char *line);
static int strip_comment(char *line) {
    // Comments start at an unquoted word boundary.
    char quote = 0;
    for (char *p = line; *p; p++) {
        if (*p == '\\' && quote != '\'' && p[1]) { p++; continue; }
        if (*p == '$' && p[1] == '(' && quote != '\'') {
            p = (char *)sub_end(p+2,1);
            if (!p) { print("sh: unmatched command substitution\n"); return 2; }
            continue;
        }
        if (*p == quote) quote = 0;
        else if (!quote && (*p == '"' || *p == '\'')) quote = *p;
        else if (!quote && *p == '#' && (p == line || p[-1] == ' ' || p[-1] == '\t')) { *p = 0; break; }
    }
    return 0;
}

static int run_command_line(char *line) {
    if (strip_comment(line)) return 2;
    bool execute = true;
    char *start = line;
    for (;;) {
        char *op = operator_at(start,true);
        char sep = op ? *op : 0;
        if (op) *op = 0;
        while (*start == ' ' || *start == '\t') start++;
        if (execute && *start) last_status = run_pipeline(start);
        if (!op || (return_target && return_target->pending)) return last_status;
        execute = sep == ';' || (sep == '&' ? last_status == 0 : last_status != 0);
        start = op + (sep == ';' ? 1 : 2);
    }
}

// Compound script commands keep a bounded stack. Loop bodies are reread from
// the file so that each iteration expands variables with their current values.
typedef struct {
    bool parent, active, loop, has_else, matched, conditional, until;
    int offset, index, count;
    char words[MAX_LINE], *argv[MAX_ARGS];
} script_frame_t;

static bool loop_test(const script_frame_t *f) {
    char condition[MAX_LINE];
    strcpy(condition,f->words);
    return (run_command_line(condition) == 0) != f->until;
}

static int loop_value(script_frame_t *f) {
    char pair[MAX_LINE];
    int n = snprintf(pair,sizeof(pair),"%s=%s",f->argv[0],f->argv[f->index]);
    return n < 0 || n >= (int)sizeof(pair) || assign(pair,false);
}

static bool keyword(char *s, const char *word) {
    int len = strlen(word);
    return !strncmp(s,word,len) && (!s[len] || s[len]==' ' || s[len]=='\t' || s[len]==';');
}

static char *skip_space(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

// Return 1 for a header, 0 for an ordinary command, -1 for invalid syntax.
// Parentheses must follow a single identifier, so quoted data and command
// substitutions cannot turn into a definition.
static int function_header(char *s, char *name, char **rest) {
    char *end = s;
    while (*end && !strchr(" \t()'\"\\$;|&<>=",*end)) end++;
    char *p = skip_space(end);
    if (*p != '(') return 0;
    size_t n = end-s;
    if (!n || n >= sizeof(functions[0].name)) return -1;
    for (size_t i=0; i<n; i++) if (!namechar(s[i],i!=0)) return -1;
    memcpy(name,s,n);
    name[n] = 0;
    if (!strcmp(name,"return") || !strcmp(name,"exit")) return -1;
    p = skip_space(p+1);
    if (*p != ')') return -1;
    *rest = skip_space(p+1);
    return 1;
}

// A closing brace is a reserved word at a command boundary. A literal '}' in
// quotes, a parameter expansion or a nested $() is part of the command.
static char *function_end(char *s) {
    for (;;) {
        s = skip_space(s);
        if (*s == '}' && (!s[1] || strchr(" \t;",s[1]))) return s;
        char *op = operator_at(s,true);
        if (!op) return NULL;
        s = op + (*op == ';' ? 1 : 2);
    }
}

static int run_file(const char *path, bool sourced) {
    if (source_depth >= 8) { print("sh: source nesting limit\n"); return 2; }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { printf("sh: cannot open %s\n",path); return 1; }
    source_depth++;
    int rc = run_script(fd,NULL,sourced);
    source_depth--;
    close(fd);
    return rc;
}

// Files stream through the read buffer. Function bodies and -c input use
// immutable text, with the same parser and byte offsets for loop back edges.
static int run_script(int fd, const char *text, bool allow_return) {
    script_frame_t *stack = malloc(8*sizeof(*stack));
    if (!stack) return 1;
    return_state_t state = {0}, *saved_return = return_target;
    return_target = allow_return ? &state : NULL;
    function_body_t *body = NULL;
    char name[40], block[512], line[MAX_LINE];
    bool need_brace = false;
    size_t length = 0;
    int n = 0, pos = 0, offset = 0, used = 0, depth = 0, rc = 0;
    for (;;) {
        if (state.pending) { rc = state.status; break; }
        if (text) {
            if (!text[offset] && !used) {
                if (depth || body) goto syntax;
                break;
            }
        } else if (pos == n) {
            n = read(fd,block,sizeof(block));
            pos = 0;
            if (n < 0) { rc = 1; break; }
            if (!n && !used) {
                if (depth || body) goto syntax;
                break;
            }
        }
        char c = text ? text[offset] : n ? block[pos++] : 0;
        if (text ? c != 0 : n != 0) offset++;
        else c = '\n';
        if (c == '\r') continue;
        if (c != '\n') {
            if (used == MAX_LINE-1 || !c) goto syntax;
            line[used++] = c;
            continue;
        }
        line[used] = 0;
        used = 0;
        if (strip_comment(line)) goto syntax;
        size_t end = strlen(line);
        while (end && (line[end-1]==' ' || line[end-1]=='\t')) line[--end] = 0;
        char *s = skip_space(line);
next_command:
        if (!*s) continue;
        script_frame_t *f = depth ? &stack[depth-1] : NULL;
        bool active = !f || f->active;
        if (!body) {
            int header = function_header(s,name,&s);
            if (header < 0) goto syntax;
            if (header) {
                body = malloc(sizeof(*body));
                if (!body) { rc = 1; break; }
                body->refs = 1;
                need_brace = true;
                length = 0;
                if (!*s) continue;
            } else if (*s == '}' && (!s[1] || strchr(" \t;",s[1]))) goto syntax;
        }
        if (body) {
            if (need_brace) {
                if (*s != '{' || (s[1] && s[1]!=' ' && s[1]!='\t')) goto syntax;
                need_brace = false;
                s = skip_space(s+1);
                if (!*s) continue;
            }
            char nested[40], *unused;
            if (function_header(s,nested,&unused)) goto syntax;
            char *brace = function_end(s);
            if (brace) *brace = 0;
            size_t len = strlen(s);
            // Remove the delimiter before an inline closing brace.
            if (brace) {
                while (len && (s[len-1]==' ' || s[len-1]=='\t')) len--;
                if (len && s[len-1]!=';') goto syntax;
                if (len) len--;
            }
            if (len) {
                if (length+len+2 > sizeof(body->text)) goto syntax;
                memcpy(body->text+length,s,len);
                length += len;
                body->text[length++] = '\n';
            }
            if (!brace) continue;
            if (!length) goto syntax;
            s = skip_space(brace+1);
            if (*s && *s!=';') goto syntax;
            if (active) {
                function_t *fn = find_function(name);
                if (!fn) {
                    if (nfunctions == MAX_FUNCTIONS) goto syntax;
                    fn = &functions[nfunctions++];
                    strcpy(fn->name,name);
                }
                body->text[length] = 0;
                drop_body(fn->body);
                fn->body = body;
                rc = last_status = 0;
            } else drop_body(body);
            body = NULL;
            if (*s) { s = skip_space(s+1); goto next_command; }
            continue;
        }
        if (keyword(s,"if") || keyword(s,"for") || keyword(s,"while") || keyword(s,"until")) {
            if (depth == 8) goto syntax;
            f = &stack[depth++];
            memset(f,0,sizeof(*f));
            f->parent = active;
            f->conditional = *s == 'w' || *s == 'u';
            f->until = *s == 'u';
            f->loop = f->conditional || *s == 'f';
            char *end = operator_at(s,true);
            if (!end || *end != ';') goto syntax;
            *end++ = 0;
            while (*end == ' ' || *end == '\t') end++;
            if (strcmp(end,f->loop ? "do" : "then")) goto syntax;
            if (!active) continue;
            if (f->conditional) {
                s += 5;
                while (*s == ' ' || *s == '\t') s++;
                if (!*s) goto syntax;
                strcpy(f->words,s);
                f->offset = offset;
                f->active = loop_test(f);
                if (!f->active) rc = last_status = 0;
            } else if (f->loop) {
                char *in, *out;
                int append;
                f->count = parse_args(s+3,f->argv,&in,&out,&append,f->words);
                if (in || out || f->count < 2 || strcmp(f->argv[1],"in")) goto syntax;
                f->index = 2;
                f->offset = offset;
                f->active = f->count > 2;
                if (f->active && loop_value(f)) goto syntax;
                if (!f->active) rc = last_status = 0;
            } else {
                s += 2;
                while (*s == ' ' || *s == '\t') s++;
                if (!*s) goto syntax;
                f->active = f->matched = run_command_line(s) == 0;
                rc = 0;
            }
        } else if (keyword(s,"elif")) {
            if (!f || f->loop || f->has_else) goto syntax;
            char *end = operator_at(s,true);
            if (!end || *end != ';') goto syntax;
            *end++ = 0;
            while (*end == ' ' || *end == '\t') end++;
            s += 4;
            while (*s == ' ' || *s == '\t') s++;
            if (!*s || strcmp(end,"then")) goto syntax;
            f->active = f->parent && !f->matched && run_command_line(s)==0;
            if (f->active) f->matched = true;
        } else if (!strcmp(s,"else")) {
            if (!f || f->loop || f->has_else) goto syntax;
            f->has_else = true;
            f->active = f->parent && !f->matched;
        } else if (!strcmp(s,"fi")) {
            if (!f || f->loop) goto syntax;
            if (f->parent) last_status = rc;
            depth--;
        } else if (!strcmp(s,"done")) {
            if (!f || !f->loop) goto syntax;
            bool again = active && (f->conditional ? loop_test(f) : ++f->index < f->count);
            if (f->parent) last_status = rc;
            if (again) {
                if ((!f->conditional && loop_value(f)) || (!text && lseek(fd,f->offset,SEEK_SET) < 0)) goto syntax;
                offset = f->offset;
                pos = n = 0;
            } else depth--;
        } else if (keyword(s,"case") || keyword(s,"then") || keyword(s,"do") ||
                   keyword(s,"else") || keyword(s,"fi") || keyword(s,"done")) {
            goto syntax;
        } else if (active) rc = run_command_line(s);
    }
    goto done;
syntax:
    printf("sh: malformed or unsupported script near byte %d\n",offset);
    rc = 2;
done:
    drop_body(body);
    free(stack);
    return_target = saved_return;
    return rc;
}

static int run_stage(char *line, bool stage) {
    char words[MAX_LINE], *argv[MAX_ARGS], *in, *out;
    int append;
    int argc = parse_args(line,argv,&in,&out,&append,words);
    if (argc < 0 || (!argc && stage)) return 2;
    return execute_command_ex(argc,argv,in,out,append,stage);
}

static int run_pipeline(char *line) {
    if (!operator_at(line,false)) return run_stage(line,false);

    // Check separators before launching any child. The parent holds at most
    // one previous read end and one new pipe, regardless of chain length.
    for (char *p = line; p;) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '|') { print("sh: empty pipeline stage\n"); return 2; }
        p = operator_at(p,false);
        if (p) p++;
    }
    int children[MAX_LINE/2+1], count = 0, input = -1, rc = 1;
    bool failed = false;
    print_flush();
    for (;;) {
        char *next = operator_at(line,false);
        int fds[2] = {-1,-1};
        if (next) {
            *next++ = 0;
            if (pipe(fds)) { failed = true; break; }
        }
        int pid = fork();
        if (!pid) {
            if (next) close(fds[0]);
            if (input >= 0 && input != 0) {
                if (dup2(input,0)<0) exit(1);
                close(input);
            }
            if (next && fds[1] != 1) {
                if (dup2(fds[1],1)<0) exit(1);
                close(fds[1]);
            }
            exit(run_stage(line,true));
            __builtin_unreachable();
        }
        if (input >= 0) close(input);
        if (next) close(fds[1]);
        input = fds[0];
        if (pid < 0) { failed = true; break; }
        children[count++] = pid;
        if (!next) break;
        line = next;
    }
    if (input >= 0) close(input);
    for (int i=0; i<count; i++) rc = wait_command(children[i]);
    return failed ? 1 : rc;
}

int main(int argc, char *argv[]) {
    for (char **e = environ; e && *e; e++) assign(*e,true);
    if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print("Usage: sh [-c \"command\" | script [args...]]\n");
        print("KyroOS shell with built-in Tmux-like window multiplexer.\n");
        print("Type 'help' inside the shell for builtins or 'win' for window management.\n");
        print_flush();
        return 0;
    }

    if (argc > 1 && !strcmp(argv[1], "-c")) {
        if (argc < 3 || strlen(argv[2]) >= MAX_LINE) return 2;
        nargs = argc > 3 ? argc - 3 : 1;
        args = argc > 3 ? argv + 3 : argv;
        // A simple -c list may contain literal newlines inside quotes.
        char line[MAX_LINE], name[40], *rest;
        strcpy(line,argv[2]);
        int ret = function_header(skip_space(line),name,&rest)
            ? run_script(-1,line,false) : run_command_line(line);
        print_flush();
        return ret;
    }

    if (argc > 1) {
        nargs = argc-1;
        args = argv+1;
        return run_file(argv[1],false);
    }
    win_init();

    gethostname(current_hostname, sizeof(current_hostname));
    current_hostname[sizeof(current_hostname) - 1] = '\0';
    if (current_hostname[0] == '\0') {
        strncpy(current_hostname, "kyroos", sizeof(current_hostname) - 1);
        current_hostname[sizeof(current_hostname) - 1] = '\0';
    }

    win_show_status();

    char line[MAX_LINE];

    while (1) {
        char cwd[256];
        if (getcwd(cwd, sizeof(cwd)) != 0 || cwd[0] == '\0') {
            strncpy(cwd, "/", sizeof(cwd) - 1);
            cwd[sizeof(cwd) - 1] = '\0';
        }

        uint32_t uid = getuid();
        char username[64];
        get_username(uid, username, sizeof(username));
        char prompt_char = (uid == 0) ? '#' : '$';

        // Colored prompt: [root@kyroos /]#
        printf("\033[1;32m%s@%s\033[0m:\033[1;34m%s\033[0m%c ", username, current_hostname, cwd, prompt_char);
        print_flush();

        read_line(line, sizeof(line));

        run_command_line(line);
    }

    return 0;
}
