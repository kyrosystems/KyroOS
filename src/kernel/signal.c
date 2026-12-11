#include "scheduler.h"
#include "uaccess.h"
#include "errno.h"
#include "sysnum.h"
#include "waitqueue.h"
#include "kstring.h"

/* sig_pending and the native syscall ABI use bit N for signal N. */
static bool default_ignore(int sig)
{
    return sig == SIGCHLD || sig == SIGCONT || sig == SIGWINCH || sig == 23;
}

static void notify_parent(thread_t *t)
{
    thread_t *parent = scheduler_find_thread(t->parent_id);
    if (parent && !(parent->action_flags[SIGCHLD] & SA_NOCLDSTOP)) signal_queue(parent,SIGCHLD);
}

/* Caller serializes the run queue (uniprocessor, interrupts disabled). */
void signal_queue(thread_t *t, int sig)
{
    if (!t || !sig || !t->sid || t->state == THREAD_DEAD) return;
    if (sig == SIGCONT || sig == SIGKILL) {
        if (t->stopped) {
            t->stopped = false;
            if (sig == SIGCONT) {
                t->continue_event = 1;
                notify_parent(t);
            }
        }
        t->sig_pending &= ~(SIGBIT(SIGSTOP)|SIGBIT(SIGTSTP)|SIGBIT(SIGTTIN)|SIGBIT(SIGTTOU));
    } else if (sig >= SIGSTOP && sig <= SIGTTOU) {
        t->sig_pending &= ~SIGBIT(SIGCONT);
    }
    if (t->sig_handlers[sig] == SIG_IGN ||
        (t->sig_handlers[sig] == SIG_DFL && default_ignore(sig))) return;
    if (sig >= SIGSTOP && sig <= SIGTTOU && t->sig_handlers[sig] == SIG_DFL &&
        !(t->sig_mask & SIGBIT(sig))) {
        if (!t->stopped) {
            t->stopped = true;
            t->stop_event = sig;
            t->continue_event = 0;
            notify_parent(t);
        }
        return;
    }
    t->sig_pending |= SIGBIT(sig);
    if (t->sig_mask & SIGBIT(sig)) return;
    if (t->state == THREAD_BLOCKED) {
        if (t->waiting_on) waitqueue_cancel(t->waiting_on,t);
        t->state = THREAD_READY;
        t->wake_ticks = 0;
    }
}

static void restart_blocked_io(struct registers *regs)
{
    if (regs->int_no != 128 || (long)regs->rax != -EINTR) return;
    if (regs->err_code != SYS_READ && regs->err_code != SYS_WRITE &&
        regs->err_code != SYS_WAITPID && regs->err_code != SYS_IOCTL) return;
    regs->rax = regs->err_code;
    regs->rip -= 2; /* int 0x80 */
}

void signal_to_user(struct registers *regs)
{
    if ((regs->cs & 3) != 3) return;
    thread_t *t = get_current_thread();
    if (!t) return;
    if (t->stopped) {
        restart_blocked_io(regs);
        schedule();
    }
    for (;;) {
        uint32_t deliver = t->sig_pending & ~t->sig_mask;
        if (!deliver) return;
        int sig = __builtin_ctz(deliver);
        t->sig_pending &= ~SIGBIT(sig);
        sighandler_t handler = t->sig_handlers[sig];
        if (handler == SIG_IGN || (handler == SIG_DFL && default_ignore(sig))) continue;
        if (handler == SIG_DFL) {
            if (sig >= SIGSTOP && sig <= SIGTTOU) {
                restart_blocked_io(regs);
                t->stopped = true;
                t->stop_event = sig;
                t->continue_event = 0;
                notify_parent(t);
                schedule();
                continue;
            }
            t->exit_signal = sig;
            thread_exit();
        }
        /* siglongjmp may unwind a handler without passing the trampoline. */
        while (t->signal_depth &&
               regs->rsp >= t->signal_stack[t->signal_depth-1].regs.rsp)
            t->signal_depth--;
        uint64_t sp = ((regs->rsp - 128) & ~15ULL) - 8;
        uint64_t trampoline = USER_SIGTRAMP;
        if (t->signal_depth == sizeof(t->signal_stack)/sizeof(t->signal_stack[0]) ||
            regs->rsp < 160 || validate_user_pointer((void *)handler,1) ||
            copy_to_user((void *)sp,&trampoline,sizeof(trampoline))) {
            t->exit_signal = SIGSEGV;
            thread_exit();
        }
        user_signal_context_t *saved = &t->signal_stack[t->signal_depth++];
        if (t->action_flags[sig] & SA_RESTART) restart_blocked_io(regs);
        saved->regs = *regs;
        saved->return_sp = sp + 8;
        saved->mask = t->suspended_mask ? t->original_mask : t->sig_mask;
        t->suspended_mask = false;
        __asm__ volatile("fxsave64 %0" : "=m"(saved->fpu));
        t->sig_mask |= t->action_masks[sig];
        if (!(t->action_flags[sig] & SA_NODEFER)) t->sig_mask |= SIGBIT(sig);
        if (t->action_flags[sig] & SA_RESETHAND) t->sig_handlers[sig] = SIG_DFL;
        regs->rip = (uint64_t)handler;
        regs->rsp = sp;
        regs->rdi = sig;
        regs->rflags &= ~(1ULL << 10); /* SysV handlers start with DF clear. */
        return;
    }
}

void sys_sigreturn(struct registers *regs)
{
    thread_t *t = get_current_thread();
    if (!t || !t->signal_depth || (regs->cs & 3) != 3) { regs->rax = -EINVAL; return; }
    user_signal_context_t *saved = &t->signal_stack[t->signal_depth-1];
    if (regs->rsp != saved->return_sp || regs->rip != USER_SIGTRAMP + 7) {
        regs->rax = -EINVAL;
        return;
    }
    t->signal_depth--;
    t->sig_mask = saved->mask;
    __asm__ volatile("fxrstor64 %0" :: "m"(saved->fpu));
    *regs = saved->regs;
}
