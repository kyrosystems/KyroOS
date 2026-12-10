#include <kyroolib.h>
#include <account.h>
#include <monocypher/monocypher.h>

#define PREFIX "$kyro-argon2id$v=19$m=19456,t=2,p=1$"
#define BLOCKS 19456u

bool account_name_ok(const char *s) {
    if (!s || !*s || strlen(s)>31 || *s=='-') return false;
    for (;*s;s++) if (!((*s>='a' && *s<='z') || (*s>='A' && *s<='Z') ||
        (*s>='0' && *s<='9') || *s=='_' || *s=='-')) return false;
    return true;
}

bool account_read_secret(const char *prompt, char secret[SECRET_MAX]) {
    print(prompt);
    print_flush();
    unsigned n=0;
    for (;;) {
        char c;
        if (read(0,&c,1)!=1) return false;
        if (c=='\r' || c=='\n') break;
        if (c=='\b' || c==127) { if (n) n--; }
        else if (c>=32 && c<127) {
            if (n<SECRET_MAX-1) secret[n]=c;
            n++;
        }
    }
    print("\n");
    if (n>=SECRET_MAX) return false;
    secret[n]=0;
    return true;
}

static const char digits[]="0123456789abcdef";
static void hex(char *out, const uint8_t *input, size_t n) {
    for (size_t i=0;i<n;i++) {
        *out++=digits[input[i]>>4];
        *out++=digits[input[i]&15];
    }
    *out=0;
}
static bool unhex(uint8_t *dst, const char *src, size_t n) {
    for (size_t i=0;i<n;i++) {
        const char *a=strchr(digits,src[2*i]), *b=strchr(digits,src[2*i+1]);
        if (!a || !b || !*a || !*b) return false;
        dst[i]=((a-digits)<<4)|(b-digits);
    }
    return true;
}

static bool derive(uint8_t hash[32], const uint8_t salt[16], const char *pw) {
    void *work=malloc(BLOCKS*1024u);
    if (!work) return false;
    crypto_argon2_config cfg={CRYPTO_ARGON2_ID,BLOCKS,2,1};
    crypto_argon2_inputs in={(const uint8_t *)pw,salt,strlen(pw),16};
    crypto_argon2(hash,32,work,cfg,in,crypto_argon2_no_extras);
    free(work); // Monocypher wipes the work area.
    return true;
}

static bool encode(const char *pw, char out[CREDENTIAL_MAX]) {
    int fd=open("/dev/urandom",O_RDONLY);
    if (fd<0) return false;
    uint8_t salt[16], hash[32];
    int n=read(fd,salt,sizeof salt);
    close(fd);
    if (n!=sizeof salt || !derive(hash,salt,pw)) return false;
    strcpy(out,PREFIX);
    char *p=out+sizeof(PREFIX)-1;
    hex(p,salt,16);
    p[32]='$';
    hex(p+33,hash,32);
    crypto_wipe(hash,sizeof hash);
    return true;
}

bool account_prompt_new(char out[CREDENTIAL_MAX]) {
    char first[SECRET_MAX], second[SECRET_MAX];
    bool ok=account_read_secret("New password: ",first) &&
            account_read_secret("Retype new password: ",second) &&
            strlen(first)>=8 && !strcmp(first,second) && encode(first,out);
    crypto_wipe(first,sizeof first);
    crypto_wipe(second,sizeof second);
    if (!ok) print("Password rejected. Use 8-63 matching characters and check entropy.\n");
    return ok;
}

// Replace a whole line atomically. Never create a new UID or silently accept
// an incomplete account database. Shadow is readable only by the login service.
int account_replace(const char *user, const char *credential) {
    char buf[8192], out[8192];
    if (!account_name_ok(user) || geteuid()) return -1;
    int fd=open("/etc/shadow",O_RDONLY);
    if (fd<0) return -1;
    int n=read(fd,buf,sizeof buf);
    close(fd);
    if (n<=0 || n>=(int)sizeof buf || buf[n-1]!='\n') return -1;
    buf[n]=0;
    size_t used=0, len=strlen(user);
    bool found=false;
    for (char *line=buf; *line;) {
        char *end=strchr(line,'\n');
        if (!end) return -1;
        size_t bytes=end-line+1;
        if (bytes>len && !strncmp(line,user,len) && line[len]==':') {
            if (found) return -1;
            int k=snprintf(out+used,sizeof(out)-used,"%s:%s\n",user,credential);
            if (k<0 || (size_t)k>=sizeof(out)-used) return -1;
            used+=k;
            found=true;
        } else {
            if (bytes>=sizeof(out)-used) return -1;
            memcpy(out+used,line,bytes);
            used+=bytes;
        }
        line=end+1;
    }
    if (!found) return -1;
    char tmp[64];
    snprintf(tmp,sizeof tmp,"/etc/.shadow-%u",(unsigned)getpid());
    uint32_t mask=umask(077);
    fd=open(tmp,O_CREAT|O_EXCL|O_WRONLY);
    umask(mask);
    if (fd<0) return -1;
    int rc=write(fd,out,used)==(long)used ? 0 : -1;
    close(fd);
    if (!rc) rc=rename(tmp,"/etc/shadow");
    if (rc) unlink(tmp);
    return rc;
}

bool account_verify(const char *user, const char *entry, const char *password) {
    uint8_t salt[16], hash[32], expected[32];
    size_t prefix=sizeof(PREFIX)-1;
    bool legacy=strlen(entry)==81 && entry[16]=='$';
    if (legacy) {
        uint8_t data[8+SECRET_MAX];
        size_t len=strlen(password);
        if (len>=SECRET_MAX || !unhex(data,entry,8) || !unhex(expected,entry+17,32)) return false;
        memcpy(data+8,password,len);
        int rc=sha256(data,8+len,hash);
        crypto_wipe(data,sizeof data);
        if (rc) return false;
    } else {
        if (strlen(entry)!=prefix+97 || strncmp(entry,PREFIX,prefix) ||
            entry[prefix+32]!='$' || !unhex(salt,entry+prefix,16) ||
            !unhex(expected,entry+prefix+33,32) || !derive(hash,salt,password)) return false;
    }
    bool ok=crypto_verify32(hash,expected)==0;
    crypto_wipe(hash,sizeof hash);
    if (ok && legacy) {
        char upgraded[CREDENTIAL_MAX];
        if (!encode(password,upgraded) || account_replace(user,upgraded))
            print("login: legacy credential migration deferred\n");
    }
    return ok;
}
