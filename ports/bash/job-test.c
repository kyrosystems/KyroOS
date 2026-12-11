/* Exercise the native process and signal ABI independently of Bash's job table. */
#include <kyroolib.h>

static volatile int visits;
static void handle(int sig)
{
    if (sig == SIGUSR1) {
        uint32_t control;
        __asm__ volatile ("stmxcsr %0" : "=m"(control));
        control ^= 0x2000; /* Change rounding mode inside the handler. */
        __asm__ volatile ("ldmxcsr %0" :: "m"(control));
        visits++;
    }
}

static int group_members(void)
{
    int p[2];
    if (pipe(p)) return 21;
    int leader = 0;
    for (int i = 0; i < 2; i++) {
        int pid = fork();
        if (pid < 0) return 22;
        if (!pid) {
            char c;
            close(p[1]);
            if (setpgid(0,leader)) return 23;
            return read(p[0],&c,1) < 0 ? 24 : 25;
        }
        if (!leader) leader = pid;
        if (setpgid(pid,leader)) return 26;
    }
    close(p[0]);
    /* Both readers may be sleeping on the same pipe when the group stops. */
    sleep_ms(50);
    if (kill(-leader,SIGTSTP)) return 27;
    for (int i = 0; i < 2; i++) {
        int status;
        if (waitpid(-leader,&status,WUNTRACED) <= 0 ||
            !WIFSTOPPED(status) || WSTOPSIG(status) != SIGTSTP) return 28;
    }
    if (kill(-leader,SIGCONT) || kill(-leader,SIGTERM)) return 29;
    for (int i = 0; i < 2; i++) {
        int status;
        if (waitpid(-leader,&status,0) <= 0 ||
            !WIFSIGNALED(status) || WTERMSIG(status) != SIGTERM) return 30;
    }
    /* Closing this pipe also checks cleanup of interrupted waiters. */
    return close(p[1]) ? 31 : 0;
}

int main(void)
{
    struct sigaction action = {.sa_handler = handle};
    uint32_t mask = SIGBIT(SIGUSR1), previous;
    uint32_t before, after;
    __asm__ volatile ("stmxcsr %0" : "=m"(before));
    if (sigaction(SIGUSR1,&action,NULL) || sigprocmask(SIG_BLOCK,&mask,&previous) ||
        kill(getpid(),SIGUSR1) || visits || sigprocmask(SIG_SETMASK,&previous,NULL) || visits != 1)
        return 1;
    __asm__ volatile ("stmxcsr %0" : "=m"(after));
    if (before != after) return 13;
    if (_sys(SYS_SIGRETURN,0,0,0,0,0,0) != -1 || errno != EINVAL) return 2;
    int p[2];
    if (pipe(p)) return 3;
    int child = fork();
    if (child < 0) return 4;
    if (!child) {
        close(p[1]);
        if (setpgid(0,0) || kill(getpid(),SIGSTOP)) return 5;
        char c;
        return read(p[0],&c,1) == 1 && c == 'x' ? 23 : 6;
    }
    close(p[0]);
    if (setpgid(child,child)) return 7;
    int status;
    if (waitpid(-child,&status,WUNTRACED) != child ||
        !WIFSTOPPED(status) || WSTOPSIG(status) != SIGSTOP) return 8;
    if (getpgid(child) != child || kill(-child,0) || kill(-child,SIGCONT)) return 9;
    if (waitpid(child,&status,WCONTINUED) != child || !WIFCONTINUED(status)) return 10;
    if (write(p[1],"x",1) != 1 || close(p[1])) return 11;
    if (waitpid(-child,&status,0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 23)
        return 12;
    return group_members();
}
