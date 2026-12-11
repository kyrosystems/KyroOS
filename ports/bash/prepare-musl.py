"""Adapt musl 1.2.5's x86-64 startup, thread pointer and syscall entry points."""
from pathlib import Path
import shutil
import sys

source = Path(sys.argv[1])
port = Path(__file__).resolve().parent


def put(path, text):
    (source/path).write_text(text)


syscalls = """#define __SYSCALL_LL_E(x) (x)
#define __SYSCALL_LL_O(x) (x)
#define IPC_64 0
long kyro_musl_call(long,long,long,long,long,long,long);
"""
# musl's internal header wraps each inline function with a casting macro.
for n in range(7):
    args = [f'a{i}' for i in range(n)]
    params = ', '.join('long '+a for a in ['nr', *args])
    call = ', '.join(['nr', *args, *(['0']*(6-n))])
    syscalls += f'static inline long __syscall{n}({params}) {{ return kyro_musl_call({call}); }}\n'
put('arch/x86_64/syscall_arch.h', syscalls)
put('arch/x86_64/pthread_arch.h', """extern uintptr_t kyro_single_tp;
static inline uintptr_t __get_tp(void) { return kyro_single_tp; }
#define MC_PC gregs[REG_RIP]
""")
# The kernel supplies a private address space per fork. Bash is single-threaded.
put('src/thread/x86_64/__set_thread_area.s', """.data
.hidden kyro_single_tp
.global kyro_single_tp
kyro_single_tp: .quad 0
.text
.global __set_thread_area
.hidden __set_thread_area
__set_thread_area:
    mov %rdi,kyro_single_tp(%rip)
    mov $1,%eax
    ret
""")
put('src/thread/x86_64/clone.s', '.global __clone\n__clone:\n mov $-38,%rax\n ret\n')
put('src/thread/x86_64/__unmapself.s', '.global __unmapself\n__unmapself:\n ud2\n')
put('src/signal/x86_64/restore.s', '.global __restore_rt\n.hidden __restore_rt\n__restore_rt:\n ud2\n')
put('src/process/x86_64/vfork.s', '.global vfork\nvfork:\n jmp fork\n')
# pthread_create is unavailable. A cancellation point can call the dispatcher
# directly, preserving the seventh argument on the stack as required by SysV.
put('src/thread/x86_64/syscall_cp.s', """.text
.global __syscall_cp_asm, __cp_begin, __cp_end, __cp_cancel
.hidden __syscall_cp_asm, __cp_begin, __cp_end, __cp_cancel
__syscall_cp_asm:
__cp_begin:
    mov %rsi,%rdi
    mov %rdx,%rsi
    mov %rcx,%rdx
    mov %r8,%rcx
    mov %r9,%r8
    mov 8(%rsp),%r9
    mov 16(%rsp),%rax
    mov %rax,8(%rsp)
    jmp kyro_musl_call
__cp_end:
__cp_cancel:
    jmp __cancel
""")
crt = source/'crt/crt1.c'
prefix, sep, body = crt.read_text().partition('void _start_c(long *p)')
assert sep
crt.write_text(prefix+(port/'start.inc').read_text())
shutil.copyfile(port/'syscalls.c',source/'src/misc/kyro_musl_call.c')
shutil.copyfile(port.parents[1]/'src/include/sysnum.h',source/'src/misc/kyro_sysnum.h')

# Keep musl's numeric address, hosts-file, service-name and search logic.
# The KyroOS resolver already uses the DHCP-selected server and validates A replies.
lookup = source/'src/network/lookup_name.c'
text = lookup.read_text()
a = text.index('static int name_from_dns(')
b = text.index('static int name_from_dns_search(',a)
head = text[a:text.index('{',a)]
lookup.write_text(text[:a]+"""extern int kyro_musl_dns4(const char *, unsigned char [4]);

"""+head+"""{
    (void)canon;
    (void)conf;
    if (family == AF_INET6) return EAI_NODATA;
    *buf = (struct address){ .family = AF_INET };
    return kyro_musl_dns4(name, buf->addr) ? 1 : EAI_NONAME;
}

"""+text[b:])
