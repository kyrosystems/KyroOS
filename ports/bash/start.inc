#include <elf.h>
#include <stdint.h>
#include <sys/syscall.h>

long kyro_musl_call(long,long,long,long,long,long,long);

void _start_c(long *stack)
{
    size_t argc = stack[0];
    char **env = (void *)stack[1], **args = (void *)stack[2];
    size_t count = 0;
    while (env && env[count]) count++;
    uintptr_t vectors[argc + 1 + count + 1 + 12];
    size_t pos = 0;
    for (size_t i = 0; i < argc; i++) vectors[pos++] = (uintptr_t)args[i];
    vectors[pos++] = 0;
    for (size_t i = 0; i < count; i++) vectors[pos++] = (uintptr_t)env[i];
    vectors[pos++] = 0;
    vectors[pos++] = AT_PAGESZ;
    vectors[pos++] = 4096;
    vectors[pos++] = AT_UID;
    vectors[pos++] = kyro_musl_call(SYS_getuid,0,0,0,0,0,0);
    vectors[pos++] = AT_EUID;
    vectors[pos++] = kyro_musl_call(SYS_geteuid,0,0,0,0,0,0);
    vectors[pos++] = AT_GID;
    vectors[pos++] = kyro_musl_call(SYS_getgid,0,0,0,0,0,0);
    vectors[pos++] = AT_EGID;
    vectors[pos++] = kyro_musl_call(SYS_getegid,0,0,0,0,0,0);
    vectors[pos++] = AT_NULL;
    vectors[pos++] = 0;
    __libc_start_main(main, argc, (char **)vectors, _init, _fini, 0);
}
