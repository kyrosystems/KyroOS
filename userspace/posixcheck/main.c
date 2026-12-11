#include <kyroolib.h>
#include <errno.h>
#include <dirent.h>
#include <tty_io.h>
#include <stdio.h>

static int failures = 0;

static void check(bool ok, const char *name) {
    print(ok ? "PASS " : "FAIL ");
    print(name);
    print("\n");
    if (!ok) failures++;
}

static bool shell_result(const char *cmd, int expected) {
    int status = system(cmd);
    return status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == expected;
}

static void test_command_io(void) {
    check(system(NULL) && shell_result("exit 37",37),"system reports shell wait status");
    check(popen("true","rw") == NULL && errno == EINVAL,"popen rejects invalid mode");
    check(pclose(stdout) == -1 && errno == EINVAL,"pclose rejects ordinary FILE");
    FILE *f = popen("echo alpha | cat - | cat | cat; exit 9","r");
    char line[32];
    bool good = f && fileno(f) >= 0 && fgets(line,sizeof(line),f) &&
                !strcmp(line,"alpha\n") && fgetc(f)==EOF && feof(f);
    int status = f ? pclose(f) : -1;
    check(good && status == (9<<8),"popen four stages, EOF and pclose status");
    f = popen("cat > /dev/null","w");
    FILE *other = popen("echo second","r");
    good = f && fputs("stdin\n",f) == 0;
    status = f ? pclose(f) : -1;
    check(good && !status,"popen write and close unused descriptors");
    good = other && fgets(line,sizeof(line),other) && !strcmp(line,"second\n");
    status = other ? pclose(other) : -1;
    check(good && !status,"pclose waits for the specified child");
    f = popen("posixcheck --emit | cat | cat","r");
    static unsigned char payload[12289];
    good = f && fread(payload,1,sizeof(payload),f) == sizeof(payload);
    for (unsigned i=0; good && i<sizeof(payload); i++) good = payload[i] == (unsigned char)(33 + i%90);
    status = f ? pclose(f) : -1;
    check(good && !status,"large pipe write and byte-exact pipeline");
    check(shell_result("x=$(echo 'two words' | cat | grep two | wc -lw); test \"$x\" = '1 2'",0),
          "cat grep wc pipeline with combined flags");
    check(shell_result("x=$(sh -c 'echo z; echo a; echo m' | sort | tail -n 2 | head -n 1); test \"$x\" = m",0),
          "sort tail head pipeline");
    check(shell_result("x=$(posixcheck --emit | grep -F ABC | wc -c); test \"$x\" = 12290",0),
          "long final line survives dynamic getline");
    check(shell_result("value=$(echo left; echo right; echo); test \"$value\" = 'left\nright'",0),
          "command substitution strips only trailing newlines");
    check(shell_result("x=outer; y=$(x=inner; echo \"$(echo $x | cat)\" ); test \"$x/$y\" = outer/inner",0),
          "nested substitution preserves local variable isolation");
    check(shell_result("echo a | exit 27",27) && shell_result("exit 43 | true",0),
          "pipeline uses final status without exiting parent shell");
    check(shell_result("value=$(exit 12)",12),"assignment inherits substitution status");
    check(shell_result("echo $(echo unfinished",2) && shell_result("echo hi |",2),
          "unfinished substitutions and empty stages rejected");
    check(shell_result("v=$(posixcheck --emit)",2),"oversized substitution drains pipe");
    check(shell_result("sh -c 'shift; test \"$#\" = 2 && test \"$1\" = \"a b\" && test \"$2\" = \"\"' app skip 'a b' ''",0),
          "shift keeps argument boundaries");
    check(shell_result("sh -c 'test \"$@\"' app a = a",0) &&
          shell_result("sh -c 'test \"$@\"' app a = b",1),"quoted positional argument list");
}

static void test_fd_paths(void) {
    int pair[2];
    if (pipe(pair)) { check(false, "descriptor aliases pipe"); return; }
    char path[40], c;
    snprintf(path, sizeof(path), "/dev/fd/%d", pair[0]);
    struct stat target, alias;
    int duplicate = open(path, O_RDONLY | O_CLOEXEC);
    check(duplicate >= 0 && !stat(path, &alias) && !fstat(duplicate, &target) &&
          alias.st_ino == target.st_ino && (target.st_mode & S_IFMT) == S_IFIFO &&
          fcntl(duplicate, F_GETFD) == FD_CLOEXEC &&
          open(path, O_WRONLY) == -1 && errno == EACCES, "descriptor alias type, access and close-on-exec");
    close(pair[0]);
    check(access(path, F_OK) == -1 && write(pair[1], "x", 1) == 1 &&
          read(duplicate, &c, 1) == 1 && c == 'x', "descriptor alias lifetime");
    close(pair[1]);
    close(duplicate);
}

static void test_directory_streams(void) {
    DIR *dir = opendir("/bin");
    check(dir && fcntl(dirfd(dir), F_GETFD) == FD_CLOEXEC, "opendir sets close-on-exec");
    if (!dir) return;
    struct dirent first, indexed;
    struct dirent *entry = readdir(dir);
    bool ok = entry != NULL;
    if (ok) first = *entry;
    long next = telldir(dir);
    check(ok && next > 0 && kyro_readdir_at(dirfd(dir), 0, &indexed) == 1 &&
          !strcmp(first.d_name, indexed.name) && first.d_ino == indexed.ino &&
          telldir(dir) == next, "directory stream and indexed ABI agree");

    int alias = dup(dirfd(dir));
    DIR *peer = fdopendir(alias);
    entry = peer ? readdir(peer) : NULL;
    struct dirent second;
    if (entry) second = *entry;
    ok = entry && peer && dirfd(peer) == alias && telldir(dir) == telldir(peer) &&
         telldir(dir) > next;
    seekdir(dir, next);
    entry = readdir(dir);
    check(ok && entry && !strcmp(entry->d_name, second.d_name) &&
          entry->d_ino == second.d_ino, "fdopendir shares cursor and seekdir restores entry");
    if (peer) closedir(peer);
    else if (alias >= 0) close(alias);

    rewinddir(dir);
    entry = readdir(dir);
    check(next > 0 && entry && !strcmp(first.d_name, entry->d_name) &&
          first.d_ino == entry->d_ino, "rewinddir restores first entry");
    rewinddir(dir);
    bool found_sh = false;
    errno = EDOM;
    while ((entry = readdir(dir)) != NULL) {
        if (!strcmp(entry->d_name, "sh")) found_sh = true;
    }
    check(found_sh && errno == EDOM && !readdir(dir) && errno == EDOM,
          "readdir preserves errno at end of directory");
    int fd = dirfd(dir);
    check(closedir(dir) == 0 && fcntl(fd, F_GETFD) == -1 && errno == EBADF,
          "closedir releases descriptor");
    fd = open("/bin/sh", O_RDONLY);
    check(fd >= 0 && !fdopendir(fd) && errno == ENOTDIR && !close(fd) &&
          !fdopendir(-1) && errno == EBADF &&
          !opendir("/bin/sh") && errno == ENOTDIR &&
          !opendir("/bin/.missing-dirent-test") && errno == ENOENT,
          "directory open errors preserve caller's descriptor");
}

static void test_at(void) {
    char name[64], cwd[MAX_FILENAME_LEN], after[MAX_FILENAME_LEN];
    snprintf(name, sizeof(name), "at-%u-%u", getuid(), getpid());
    struct stat st, other;
    int tmp = openat(-1, "/tmp", O_RDONLY | O_DIRECTORY);
    bool ok = tmp >= 0 && !getcwd(cwd, sizeof(cwd)) && !chdir("/tmp");
    uint32_t mask = umask(0027);
    int made = mkdirat(AT_FDCWD, name, 0777);
    int dir = openat(tmp, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    check(ok && !made && dir >= 0 && !fstatat(tmp, name, &st, 0) &&
          S_ISDIR(st.st_mode) && (st.st_mode & 0777) == 0750 &&
          fcntl(dir, F_GETFD) == FD_CLOEXEC, "mkdirat cwd, umask and directory descriptor");
    int file = openat(dir, "./item", O_CREAT | O_EXCL | O_RDWR, 0666);
    umask(mask);
    check(ok && !chdir(cwd) && file >= 0 && write(file, "abc", 3) == 3 &&
          !fstatat(dir, "item", &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode) &&
          (st.st_mode & 0777) == 0640 && st.st_size == 3 &&
          !fstatat(file, "", &other, AT_EMPTY_PATH) && st.st_ino == other.st_ino &&
          !getcwd(after, sizeof(after)) && !strcmp(cwd, after),
          "openat and fstatat stay relative to dirfd across chdir");
    check(openat(dir, "item", O_CREAT | O_EXCL | O_WRONLY, 0600) == -1 && errno == EEXIST &&
          openat(dir, "item", O_RDONLY | O_DIRECTORY) == -1 && errno == ENOTDIR &&
          openat(file, "other", O_RDONLY) == -1 && errno == ENOTDIR &&
          openat(-1, "other", O_RDONLY) == -1 && errno == EBADF &&
          fstatat(dir, "", &st, 0) == -1 && errno == ENOENT &&
          fstatat(dir, "item", &st, AT_REMOVEDIR) == -1 && errno == EINVAL &&
          fstatat(dir, "item/", &st, 0) == -1 && errno == ENOTDIR &&
          fstatat(dir, "missing/../item", &st, 0) == -1 && errno == ENOENT &&
          unlinkat(dir, "item", AT_SYMLINK_NOFOLLOW) == -1 && errno == EINVAL,
          "dirfd errors, exclusive create and component checks");
    check(!fchmodat(dir, "item", 0600, AT_SYMLINK_NOFOLLOW) &&
          !faccessat(dir, "item", R_OK | W_OK, AT_EACCESS) &&
          faccessat(dir, "item", X_OK, 0) == -1 && errno == EACCES &&
          !fstatat(dir, "item", &st, 0) && (st.st_mode & 0777) == 0600,
          "fchmodat and faccessat");
    int owner = fchownat(dir, "item", UINT32_MAX, UINT32_MAX, 0);
    check(getuid() ? owner == -1 && errno == EPERM : !owner &&
          !fstatat(dir, "item", &st, 0) && !st.st_uid && !st.st_gid,
          "fchownat privileges and unchanged ids");
    int secret = openat(dir, "private", O_CREAT | O_EXCL | O_RDWR, 0);
    char byte = 0;
    check(secret >= 0 && !fstat(secret, &st) && !(st.st_mode & 0777) &&
          write(secret, "p", 1) == 1 && pread(secret, &byte, 1, 0) == 1 && byte == 'p' &&
          (!getuid() || (openat(dir, "private", O_RDONLY) == -1 && errno == EACCES)) &&
          !unlinkat(dir, "private", 0), "openat mode zero preserves only existing file access");
    close(secret);
    int sub = mkdirat(dir, "sub/", 0700) == 0 ? openat(dir, "sub", O_RDONLY | O_DIRECTORY) : -1;
    if (getuid()) {
        check(!fchmodat(dir, "sub", 0600, 0) &&
              fstatat(dir, "sub/../item", &st, 0) == -1 && errno == EACCES &&
              mkdirat(sub, "blocked", 0700) == -1 && errno == EACCES &&
              !fchmodat(dir, "sub", 0700, 0), "dirfd rechecks search permissions before dot-dot");
    }
    check(sub >= 0 && !renameat(dir, "item", sub, "new") &&
          !fstatat(sub, "../sub//new", &st, 0) && st.st_ino == other.st_ino &&
          unlinkat(dir, "sub", AT_REMOVEDIR) == -1 && errno == ENOTEMPTY &&
          unlinkat(dir, "sub", 0) == -1 && errno == EISDIR &&
          !unlinkat(sub, "new", 0) && !fstat(file, &st) && st.st_size == 3,
          "renameat across directories and unlinkat open file");
    close(file);
    int alias = dup(sub);
    close(sub);
    check(alias >= 0 && !unlinkat(dir, "sub", AT_REMOVEDIR) &&
          !fstatat(alias, ".", &st, 0) && S_ISDIR(st.st_mode) &&
          mkdirat(alias, "orphan", 0700) == -1 && errno == ENOENT,
          "removed directory pinned until last close and rejects creation");
    close(alias);
    close(dir);
    check(!unlinkat(tmp, name, AT_REMOVEDIR), "unlinkat directory cleanup");
    close(tmp);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1],"--emit")) {
        static unsigned char data[12289];
        for (unsigned i=0;i<sizeof(data);i++) data[i] = (unsigned char)(33 + i%90);
        return write(1,data,sizeof(data)) == (int)sizeof(data) ? 0 : 1;
    }
    if (argc == 2) {
        char *val = getenv("EXEC_TEST");
        return atoi(argv[1]) == (int)getpid() && val && !strcmp(val,"ok") ? 23 : 24;
    }
    struct timespec ts, duration = {0, 10000000};
    check(getppid() > 0, "parent id");
    struct winsize window;
    int tty = open("/dev/tty", O_RDONLY);
    check(tty >= 0 && !ioctl(tty,TIOCGWINSZ,&window) && window.ws_col && window.ws_row &&
          window.ws_xpixel/8 == window.ws_col && window.ws_ypixel/16 == window.ws_row,
          "console terminal dimensions");
    close(tty);
    check(clock_getres(CLOCK_MONOTONIC, &ts) == 0 && ts.tv_nsec == 10000000, "PIT resolution");
    check(clock_gettime(CLOCK_REALTIME, &ts) == 0 && ts.tv_sec > 1700000000, "UTC wall clock");
    uint64_t before = get_ticks();
    check(nanosleep(&duration, NULL) == 0 && get_ticks() > before, "nanosleep");
    check(clock_gettime(-1, &ts) == -1 && errno == EINVAL, "invalid clock");
    check(sched_yield() == 0, "sched_yield");
    check(access("/bin/sh", X_OK) == 0 && access("/usr/local/bin", F_OK) == 0, "executable paths");
    check(access("/tmp/no-such-file", F_OK) < 0 && errno == ENOENT, "access ENOENT");
    uint8_t digest[32];
    const uint8_t expected[] = {0xff,0xe0,0x54,0xfe,0x7a,0xe0,0xcb,0x6d,0xc6,0x5c,0x3a,0xf9,0xb6,0x1d,0x52,0x9,0xf4,0x39,0x85,0x1d,0xb4,0x3d,0xb,0xa5,0x99,0x73,0x37,0xdf,0x15,0x46,0x68,0xeb};
    uint8_t data[64];
    memset(data, 'a', 64);
    check(!sha256(data, 64, digest) && !memcmp(digest, expected, 32), "SHA-256 block boundary");
    struct pollfd invalid[2] = {{-1,POLLIN,0}, {444,POLLIN,0}};
    check(poll(invalid,2,0) == 1 && !invalid[0].revents && invalid[1].revents == POLLNVAL, "poll invalid fd");
    check(poll(NULL,0,10) == 0, "poll timeout");
    int rx = socket(AF_INET, SOCK_DGRAM, 0), tx = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in local = {.sin_family=AF_INET, .sin_addr=0x7f000001, .sin_port=htons(43434)};
    struct sockaddr_in peer = {0};
    socklen_t slen = sizeof(peer);
    int kind = 0;
    socklen_t klen = sizeof(kind);
    check(rx >= 0 && tx >= 0 && !bind(rx,&local,sizeof(local)), "UDP bind");
    check(!getsockopt(rx,SOL_SOCKET,SO_TYPE,&kind,&klen) && kind == SOCK_DGRAM, "socket type");
    check(!connect(tx,&local,sizeof(local)) && !getpeername(tx,&peer,&slen) &&
          peer.sin_port == local.sin_port, "UDP connect and getpeername");
    check(send(tx,"first",5,0) == 5 && send(tx,"two",3,0) == 3, "UDP send to loopback");
    struct pollfd udp = {rx,POLLIN,0};
    char packet[8] = {0};
    check(poll(&udp,1,100) == 1 && (udp.revents & POLLIN) &&
          recvfrom(rx,packet,2,0,&peer,&slen) == 2 && !memcmp(packet,"fi",2) &&
          peer.sin_port && peer.sin_addr == 0x7f000001, "UDP truncate and source");
    check(poll(&udp,1,100) == 1 && recv(rx,packet,sizeof(packet),0) == 3 &&
          !memcmp(packet,"two",3) && !poll(&udp,1,0), "UDP message boundaries");
    close(tx);
    close(rx);
    int listener = socket(AF_INET,SOCK_STREAM,0), client = socket(AF_INET,SOCK_STREAM,0);
    check(listener >= 0 && !bind(listener,&local,sizeof(local)) && !listen(listener,1), "TCP listen");
    struct pollfd incoming = {listener,POLLIN,0};
    int accepted = -1;
    if (client >= 0 && !connect(client,&local,sizeof(local)) && poll(&incoming,1,100) > 0) {
        size_t length = sizeof(peer);
        accepted = accept(listener,&peer,&length);
    }
    check(accepted >= 0 && peer.sin_addr == local.sin_addr && peer.sin_port, "TCP accept peer");
    if (accepted >= 0) {
        struct pollfd ready = {accepted,POLLIN,0};
        check(send(client,"hello",5,0) == 5 && poll(&ready,1,100) == 1 &&
              recv(accepted,packet,sizeof(packet),0) == 5 && !memcmp(packet,"hello",5), "TCP loopback");
        check(!shutdown(client,2) && !close(client), "TCP shutdown then close");
        close(accepted);
    } else if (client >= 0) close(client);
    close(listener);
    char byte = 0;
    check(read(-1, &byte, 1) == -1 && errno == EBADF, "invalid descriptor errno");
    check(execve((const char *)0x0000800000000000ULL, NULL, NULL) == -1 && errno == EFAULT,
          "noncanonical exec path rejected");
    void *p = mmap(NULL, 8192, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    check(p != MAP_FAILED, "anonymous mmap");
    if (p != MAP_FAILED) {
        uint8_t *bytes = p;
        bool zero = true;
        for (int i = 0; i < 8192; i++) if (bytes[i]) zero = false;
        check(zero, "mapping is zero filled");
        bytes[0] = 0x42; bytes[8191] = 0x24;
        check(mprotect(p, 8192, PROT_READ) == 0, "read-only protection");
        check(bytes[0] == 0x42 && bytes[8191] == 0x24, "protection preserves data");
        int zero_fd = open("/dev/zero", O_RDONLY);
        check(zero_fd >= 0 && read(zero_fd, p, 1) == -1 && errno == EFAULT, "read rejects protected output buffer");
        if (zero_fd >= 0) close(zero_fd);
        check(mprotect(p, 4096, PROT_NONE) == 0, "PROT_NONE");
        check(mprotect(p, 8192, PROT_READ | PROT_WRITE) == 0, "restore access");
        bytes[0] = 0x55;
        check(mprotect((void *)((uintptr_t)p + 1), 4096, PROT_READ) == -1,
              "unaligned mprotect rejected");
        check(munmap(p, 8192) == 0, "munmap");
        check(mprotect(p, 8192, PROT_READ) == -1, "unmapped mprotect rejected");
    }
    check(munmap((void *)0xFFFFFFFF80000000ULL, 4096) == -1,
          "cannot unmap kernel");
    check(mmap(NULL, 4096, PROT_READ, MAP_SHARED | MAP_ANONYMOUS, -1, 0) == MAP_FAILED,
          "unsupported sharing fails explicitly");
    check(mmap(NULL, 0, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED,
          "zero length mmap rejected");
    char longname[96] = "/tmp/";
    memset(longname+5,'a',70);
    longname[75] = 0;
    int longfd = open(longname,O_CREAT|O_RDWR);
    if (longfd >= 0) close(longfd);
    longname[74] = 'b';
    check(longfd >= 0 && access(longname,F_OK) < 0, "distinct path components beyond 63 bytes");
    longname[74] = 'a';
    if (longfd >= 0) unlink(longname);
    char test_path[80];
    sprintf(test_path, "/tmp/posixcheck-%u.txt", getuid());
    int fd = open(test_path, O_CREAT | O_TRUNC | O_RDWR);
    check(fd >= 0, "create test file");
    if (fd >= 0) {
        check(write(fd, "abcd", 4) == 4, "write file");
        check(open(test_path,O_CREAT|O_EXCL|O_WRONLY) == -1 && errno == EEXIST, "exclusive create");
        check(pwrite(fd,"z",1,7) == 1 && lseek(fd,0,1) == 4, "pwrite preserves offset");
        check(pread(fd,&byte,1,6) == 1 && !byte && lseek(fd,0,1) == 4, "pread zero-filled gap");
        check(pread(fd,&byte,1,-1) == -1 && errno == EINVAL, "negative offset");
        lseek(fd, 0, 0);
        int copy = dup(fd);
        char c = 0;
        check(copy >= 0, "dup file");
        check(read(fd, &c, 1) == 1 && c == 'a', "read original descriptor");
        check(read(copy, &c, 1) == 1 && c == 'b', "dup shares file offset");
        close(fd);
        check(read(copy, &c, 1) == 1 && c == 'c', "dup survives original close");
        int other = fcntl(copy,F_DUPFD_CLOEXEC,8);
        check(other >= 8 && fcntl(other,F_GETFD) == FD_CLOEXEC &&
              !fcntl(other,F_SETFD,0) && !fcntl(other,F_GETFD), "fcntl duplicate and flags");
        if (other >= 0) close(other);
        check(!ftruncate(copy,0) && lseek(copy,0,0) == 0, "ftruncate");
        char left[] = "ab", right[] = "cd";
        struct iovec vec[] = {{left,2},{right,2}};
        check(writev(copy,vec,2) == 4 && !lseek(copy,0,0), "writev");
        memset(left,0,2); memset(right,0,2);
        check(readv(copy,vec,2) == 4 && !strcmp(left,"ab") && !strcmp(right,"cd"), "readv");
        char moved[80];
        sprintf(moved, "/tmp/moved-%u.txt", getuid());
        check(!rename(test_path,moved) && access(test_path,F_OK) < 0 && !truncate(moved,2), "rename and truncate");
        check(!unlink(moved) && pread(copy,packet,4,0) == 2 && !memcmp(packet,"ab",2),
              "open descriptor survives unlink");
        close(copy);
    }
    int ends[2];
    if (pipe(ends) == 0) {
        int writer = dup(ends[1]);
        close(ends[1]);
        char c = 0;
        check(write(writer, "p", 1) == 1, "duplicated pipe stays open");
        struct pollfd pf = {ends[0], POLLIN, 0};
        check(poll(&pf,1,0) == 1 && pf.revents == POLLIN, "pipe ready");
        fd_set reads;
        FD_ZERO(&reads);
        FD_SET(ends[0],&reads);
        struct timeval instant = {0,0};
        check(select(ends[0]+1,&reads,NULL,NULL,&instant)==1 && FD_ISSET(ends[0],&reads), "select readable pipe");
        close(writer);
        check(poll(&pf,1,0) == 1 && (pf.revents & POLLHUP), "pipe hangup");
        check(read(ends[0], &c, 1) == 1 && c == 'p', "pipe buffered data");
        check(read(ends[0], &c, 1) == 0, "pipe EOF after last writer");
        close(ends[0]);
        check(select(ends[0]+1,&reads,NULL,NULL,&instant)==-1 && errno==EBADF,"select closed fd");
        instant.tv_usec = 1000000;
        check(select(0,NULL,NULL,NULL,&instant)==-1 && errno==EINVAL,"select bad timeout");
    } else check(false, "create pipe");
    int status = 0;
    int parent = getpid();
    int clone = fork();
    if (!clone) {
        if (getppid() != parent) exit(24);
        char me[24];
        snprintf(me,sizeof(me),"%u",getpid());
        char *av[] = {"/bin/posixcheck",me,NULL}, *env[] = {"EXEC_TEST=ok",NULL};
        execve(av[0],av,env);
        exit(25);
    }
    check(clone > 0 && waitpid(clone,&status,0) == clone && WEXITSTATUS(status) == 23, "fork, execve preserves pid, env and wait");
    check(!setenv("EXEC_TEST","ok",1) && !setenv("EXEC_TEST","bad",0) &&
          !strcmp(getenv("EXEC_TEST"),"ok"), "setenv no overwrite");
    clone = fork();
    if (!clone) {
        char me[24];
        snprintf(me,sizeof(me),"%u",getpid());
        setenv("PATH","/missing:/bin",1);
        execlp("posixcheck","posixcheck",me,(char *)NULL);
        exit(26);
    }
    check(clone > 0 && waitpid(clone,&status,0)==clone && WEXITSTATUS(status)==23,"execlp PATH and environment");
    check(!unsetenv("EXEC_TEST") && !getenv("EXEC_TEST") && !unsetenv("EXEC_TEST"),"unsetenv");
    check(setenv("bad=key","value",1)<0 && errno==EINVAL,"setenv invalid name");
    char *args[] = {"/bin/false", NULL};
    int child = kyro_spawn(args[0], args, NULL);
    check(child >= 0, "spawn child");
    if (child >= 0) {
        check(waitpid(-1, &status, 0) == child, "wait for any child");
        check(WIFEXITED(status) && WEXITSTATUS(status) == 1, "encoded child exit status");
    }
    check(waitpid(getpid(), &status, WNOHANG) == -1, "cannot wait for self");
    test_at();
    test_fd_paths();
    test_directory_streams();
    test_command_io();
    print_flush();
    // Console marker lets the host test observe results even under redirection
    int console = open("/dev/console", O_WRONLY);
    if (console >= 0) {
        const char *result = failures ? "POSIXCHECK: FAIL\n" : "POSIXCHECK: PASS\n";
        write(console, result, strlen(result));
        close(console);
    }
    return failures ? 1 : 0;
}
