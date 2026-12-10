#include "kyroolib.h"
#include <errno.h>

static int fail(int code) { errno = code; return -1; }

int select(int nfds, fd_set *rd, fd_set *wr, fd_set *except, struct timeval *timeout) {
    if (nfds < 0 || nfds > FD_SETSIZE) return fail(EINVAL);
    int ms = -1;
    if (timeout) {
        uint64_t delay = (uint64_t)timeout->tv_sec*1000 + (timeout->tv_usec+999ULL)/1000;
        if (timeout->tv_usec >= 1000000 || delay > INT32_MAX) return fail(EINVAL);
        ms = (int)delay;
    }
    struct pollfd fds[FD_SETSIZE];
    int count = 0;
    for (int i=0; i<nfds; ++i) {
        int mask = (rd && FD_ISSET(i,rd) ? POLLIN : 0) | (wr && FD_ISSET(i,wr) ? POLLOUT : 0);
        if (mask || (except && FD_ISSET(i,except))) fds[count++] = (struct pollfd){i,mask,0};
    }
    // A hangup on an exception-only descriptor must not wake select early.
    uint64_t start = get_ticks();
    for (;;) {
        int rc = poll(fds,count,ms);
        if (rc < 0) return -1;
        fd_set read_ready = {0}, write_ready = {0};
        int ready = 0;
        for (int i=0; i<count; i++) {
            int fd = fds[i].fd, ev = fds[i].revents;
            if (ev & POLLNVAL) return fail(EBADF);
            if ((fds[i].events & POLLIN) && (ev & (POLLIN|POLLERR|POLLHUP))) {
                FD_SET(fd,&read_ready);
                ready++;
            }
            if ((fds[i].events & POLLOUT) && (ev & (POLLOUT|POLLERR))) {
                FD_SET(fd,&write_ready);
                ready++;
            }
        }
        if (!rc || ready || ms == 0) {
            if (rd) *rd = read_ready;
            if (wr) *wr = write_ready;
            if (except) FD_ZERO(except); // No urgent socket data in the current stack.
            return ready;
        }
        sleep_ms(10);
        if (timeout) {
            uint64_t elapsed = (get_ticks()-start)*10;
            uint64_t delay = (uint64_t)timeout->tv_sec*1000 + (timeout->tv_usec+999ULL)/1000;
            ms = elapsed >= delay ? 0 : (int)(delay-elapsed);
        }
    }
}

// Only strings created here are owned by libc. Startup strings live on the stack.
static char *envv[33];
static bool owned[32];

static int mutate(const char *key, const char *value, int replace) {
    if (!key || !*key || strchr(key,'=')) return fail(EINVAL);
    size_t n = strlen(key);
    int count=0;
    if (environ != envv) {
        while (environ && environ[count]) {
            if (count == 32) return fail(E2BIG);
            envv[count] = environ[count];
            owned[count++] = false;
        }
        envv[count] = NULL;
        environ = envv;
    } else while (envv[count]) ++count;
    int i=0;
    while (i<count && (strncmp(envv[i],key,n) || envv[i][n]!='=')) ++i;
    if (i<count && !replace) return 0;
    if (!value) {
        if (i==count) return 0;
        if (owned[i]) free(envv[i]);
        for (; i+1<count; i++) { envv[i]=envv[i+1]; owned[i]=owned[i+1]; }
        envv[i]=NULL;
        owned[i]=false;
        return 0;
    }
    size_t m = strlen(value);
    if (i==32 || n>254 || m>254-n) return fail(E2BIG);
    char *entry = malloc(n+m+2);
    if (!entry) return fail(ENOMEM);
    memcpy(entry,key,n);
    entry[n]='=';
    memcpy(entry+n+1,value,m+1);
    if (i<count && owned[i]) free(envv[i]);
    envv[i]=entry;
    owned[i]=true;
    if (i==count) envv[i+1]=NULL;
    return 0;
}

int setenv(const char *key,const char *value,int replace) {
    return value ? mutate(key,value,replace) : fail(EINVAL);
}

int unsetenv(const char *key) { return mutate(key,NULL,1); }

int execv(const char *file, char *const argv[]) { return execve(file,argv,environ); }

int execvp(const char *file, char *const argv[]) {
    if (!file || !*file) return fail(ENOENT);
    if (strchr(file,'/')) return execv(file,argv);
    const char *dir = getenv("PATH");
    if (!dir) dir = "/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin";
    size_t flen = strlen(file);
    int error = ENOENT;
    while (*dir) {
        const char *end = strchr(dir,':');
        size_t n = end ? (size_t)(end-dir) : strlen(dir);
        char path[256];
        if (n && n+flen+2 <= sizeof(path)) {
            memcpy(path,dir,n);
            path[n]='/';
            memcpy(path+n+1,file,flen+1);
            execv(path,argv);
            if (errno == EACCES) error=EACCES;
            else if (errno != ENOENT && errno != ENOTDIR) return -1;
        } else if (n && error == ENOENT) error = ENAMETOOLONG;
        if (!end) break;
        dir=end+1;
    }
    return fail(error);
}

static int exec_list(const char *file,const char *first,va_list args,bool search,bool env) {
    char *argv[32];
    int n = 0;
    for (const char *s=first; s; s=va_arg(args,const char *)) {
        if (n == 31) return fail(E2BIG);
        argv[n++]=(char *)s;
    }
    argv[n]=NULL;
    if (env) return execve(file,argv,va_arg(args,char **));
    return search ? execvp(file,argv) : execv(file,argv);
}

#define EXEC_LIST(name,search,env) \
    int name(const char *file,const char *first,...) { \
        va_list args; va_start(args,first); \
        int rc=exec_list(file,first,args,search,env); \
        va_end(args); return rc; \
    }
EXEC_LIST(execl,false,false)
EXEC_LIST(execlp,true,false)
EXEC_LIST(execle,false,true)
