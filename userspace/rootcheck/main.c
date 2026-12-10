#include <kyroolib.h>
#include <kyro_root.h>

// Only for a throwaway installation created by --persistence. Exclusive
// creation prevents an existing user's test directory from being overwritten.
#define CHECK(c) do { if (!(c)) { printf("ROOTCHECK FAIL line %d\n",__LINE__); return 1; } } while (0)
#define DIR "/root/kyro-root-test"
static const char data[]="durable data";
int main(int argc, char **argv) {
    if (argc!=2 || geteuid() || access(KR_MARKER,F_OK)) return 2;
    bool seed = !strcmp(argv[1],"seed"), verify = !strcmp(argv[1],"verify");
    if (!seed && !verify && strcmp(argv[1],"recover")) return 2;
    struct stat st;
    if (seed) {
        CHECK(!mkdir(DIR));
        int fd=open(DIR "/old",O_CREAT|O_EXCL|O_WRONLY);
        CHECK(fd>=0 && write(fd,data,sizeof data)==sizeof data);
        close(fd);
        CHECK(!rename(DIR "/old",DIR "/file"));
        CHECK(!chmod(DIR "/file",0640));
        CHECK(!chown(DIR "/file",1000,1000));
        fd=open("/tmp/transient",O_CREAT|O_EXCL|O_WRONLY);
        CHECK(fd>=0);
        close(fd);
    } else {
        CHECK(access("/tmp/transient",F_OK)<0);
        CHECK(access(DIR "/old",F_OK)<0);
        CHECK(!stat(DIR "/file",&st) && (st.st_mode&0777)==0640 &&
              st.st_uid==1000 && st.st_gid==1000 && st.st_size==sizeof data);
        int fd=open(DIR "/file",O_RDONLY);
        char buf[64];
        CHECK(fd>=0 && read(fd,buf,sizeof buf)==sizeof data && !memcmp(buf,data,sizeof data));
        close(fd);
        fd=open("/etc/passwd",O_RDONLY);
        char users[4096];
        int n=read(fd,users,sizeof users-1);
        CHECK(n>0);
        users[n]=0;
        CHECK(strstr(users,"lockedtest:x:"));
        close(fd);
        if (verify) {
            CHECK(!chmod(DIR,0700));
            CHECK(!chmod(DIR,0710)); // host corrupts this generation only
        } else CHECK(!stat(DIR,&st) && (st.st_mode&0777)==0700);
    }
    printf("ROOTCHECK PASS %s\n",argv[1]);
    return 0;
}
