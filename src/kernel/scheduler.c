#define KYRO_KERNEL_DISPLAY
#include "display.h"
#include "scheduler.h"
#include "heap.h"
#include "isr.h"
#include "log.h"
#include "pmm.h" 
#include "thread.h"
#include "tss.h"
#include "vmm.h"    
#include <stddef.h> 
#include "kstring.h"
#include "socket.h"

#include "pipe.h"
#include "errno.h"
#include "waitqueue.h"
#include "fb.h"
#include "spinlock.h"
#include <stdbool.h>

static spinlock_t sched_lock;
static thread_t *ready_queue = NULL;
thread_t *console_focus = NULL; // keyboard focus owner (see scheduler.h) 
thread_t *current_thread = NULL;

typedef struct {
  uint64_t pid;
  uint64_t parent_id, pgid;
  int status;
  int active;
} dead_child_record_t;

#define MAX_DEAD_RECORDS 64
static dead_child_record_t dead_records[MAX_DEAD_RECORDS];

void scheduler_init() {
  spinlock_init(&sched_lock);
  ready_queue = NULL;
  memset(dead_records, 0, sizeof(dead_records));
}

void scheduler_add_thread(thread_t *thread) {
  if (!thread) return;
  uint64_t iflags = spinlock_acquire_irqsave(&sched_lock);
  if (ready_queue == NULL) {
    ready_queue = thread;
    thread->next = thread; 
  } else {
    thread->next = ready_queue->next;
    ready_queue->next = thread;
    ready_queue = thread; 
  }
  spinlock_release_irqrestore(&sched_lock, iflags);
}

thread_t *get_current_thread() { return current_thread; }

static bool scheduler_pid_alive_locked(uint64_t pid) {
  if (!ready_queue) return false;
  thread_t *c = ready_queue;
  do {
    if (c->id == pid && c->state != THREAD_DEAD) return true;
    c = c->next;
  } while (c && c != ready_queue);
  return false;
}

thread_t *scheduler_find_thread(uint64_t pid) {
  uint64_t iflags = spinlock_acquire_irqsave(&sched_lock);
  thread_t *found = NULL;
  if (ready_queue) {
    thread_t *c = ready_queue;
    do {
      if (c->id == pid && c->state != THREAD_DEAD) {
        found = c;
        break;
      }
      c = c->next;
    } while (c && c != ready_queue);
  }
  spinlock_release_irqrestore(&sched_lock, iflags);
  return found;
}

// Reap THREAD_DEAD threads: free kernel stack, fd table (sockets/pipes) and the
// user address space. Without this every exited process leaked its whole
// address space (~MBs per command). Called from schedule() after a context
// switch, in the resumed thread's context, with interrupts disabled.
static void scheduler_reap_dead(thread_t *guard) {
  thread_t *dead_list = NULL;

  uint64_t iflags = spinlock_acquire_irqsave(&sched_lock);
  if (ready_queue) {
    int count = 0;
    thread_t *c = ready_queue;
    do { count++; c = c->next; } while (c && c != ready_queue && count < 1024);
    if (count < 1024) {
      thread_t *prev = ready_queue;
      thread_t *cur = ready_queue->next;
      for (int i = 0; i < count && cur && ready_queue; i++) {
        thread_t *next = cur->next;
        if (cur->state == THREAD_DEAD && cur != guard) {
          // Unlink cur from ready_queue
          if (cur->next == cur) {
            ready_queue = NULL;
          } else {
            prev->next = cur->next;
            if (ready_queue == cur) {
              ready_queue = prev;
            }
          }
          if (console_focus == cur) console_focus = NULL;
          if (cur->waiting_on) waitqueue_cancel(cur->waiting_on,cur);
          if (cur->pgid == (uint64_t)tty_foreground_group &&
              !scheduler_group_exists(cur->sid,tty_foreground_group)) {
            /* The shell may have exited before it could restore the terminal. */
            tty_foreground_group = (int)cur->sid;
            thread_t *parent = ready_queue;
            if (parent) do {
              if (parent->id == cur->parent_id && parent->sid == cur->sid) {
                tty_foreground_group = (int)parent->pgid;
                break;
              }
              parent = parent->next;
            } while (parent != ready_queue);
          }

          // Discard any orphaned dead records belonging to this dying parent
          for (int r = 0; r < MAX_DEAD_RECORDS; r++) {
            if (dead_records[r].active && dead_records[r].parent_id == cur->id) {
              dead_records[r].active = 0;
            }
          }

          // Only record child termination if parent is still alive to waitpid on it
          if (scheduler_pid_alive_locked(cur->parent_id)) {
            int slot = -1;
            for (int r = 0; r < MAX_DEAD_RECORDS; r++) {
              if (!dead_records[r].active) {
                slot = r;
                break;
              }
            }
            if (slot < 0) {
              // Reclaim stale records whose parents are no longer alive
              for (int r = 0; r < MAX_DEAD_RECORDS; r++) {
                if (dead_records[r].active &&
                    !scheduler_pid_alive_locked(dead_records[r].parent_id)) {
                  dead_records[r].active = 0;
                  if (slot < 0) slot = r;
                }
              }
            }
            if (slot >= 0) {
              dead_records[slot].pid = cur->id;
              dead_records[slot].parent_id = cur->parent_id;
              dead_records[slot].pgid = cur->pgid;
              dead_records[slot].status = cur->exit_signal ? cur->exit_signal : (cur->exit_status & 255) << 8;
              thread_t *parent = ready_queue;
              do {
                if (parent->id == cur->parent_id) { signal_queue(parent,SIGCHLD); break; }
                parent = parent->next;
              } while (parent != ready_queue);
              dead_records[slot].active = 1;
            }
          }

          cur->next = dead_list;
          dead_list = cur;
        } else {
          prev = cur;
        }
        cur = next;
      }
    }
  }
  spinlock_release_irqrestore(&sched_lock, iflags);

  while (dead_list) {
    thread_t *cur = dead_list;
    dead_list = cur->next;
    cur->next = NULL;

    for (int f = 0; f < MAX_FILES; f++) fd_release(&cur->fd_table[f]);

    // Destroy user address space; switch away first if CR3 still points to it
    if (cur->pml4 && cur->pml4 != kernel_pml4) {
      if (cur->pml4 == vmm_get_current_pml4()) {
        vmm_switch_address_space(kernel_pml4);
      }
      vmm_destroy_address_space(cur->pml4);
    }
    display_release(cur);
    fb_release_graphics_owner(cur->id);
    if (cur->stack) kfree(cur->stack);
    kfree(cur);
    klog(LOG_DEBUG, "REAPER: reaped dead thread (address space freed)");
  }
}

int tty_foreground_group;
uint64_t tty_session;

bool scheduler_group_exists(uint64_t sid, int pgid) {
  thread_t *p = ready_queue;
  if (p) do {
    if (p->sid == sid && p->pgid == (uint64_t)pgid && p->state != THREAD_DEAD) return true;
    p = p->next;
  } while (p != ready_queue);
  return false;
}

int scheduler_setpgid(int pid, int pgid) {
  thread_t *self = get_current_thread();
  if (pid < 0 || pgid < 0) return -EINVAL;
  thread_t *p = pid ? scheduler_find_thread(pid) : self;
  if (!p || (p != self && p->parent_id != self->id)) return -ESRCH;
  if (p != self && p->execed) return -EACCES;
  if (p->sid != self->sid || p->id == p->sid) return -EPERM;
  if (!pgid) pgid = p->id;
  if (pgid != (int)p->id && !scheduler_group_exists(self->sid,pgid)) return -EPERM;
  p->pgid = pgid;
  return 0;
}

/* An IRQ handler may signal the console's foreground group. All other
   senders pass process credential checks, including permission probes. */
int scheduler_signal(int pid, int sig, bool terminal) {
  if (sig < 0 || sig >= 32) return -EINVAL;
  thread_t *self = get_current_thread(), *p = ready_queue;
  bool found = false, allowed = false;
  if (p) do {
    bool match = pid > 0 ? p->id == (uint64_t)pid :
      pid == 0 ? p->pgid == self->pgid :
      pid == -1 ? p != self && p->id != p->sid :
      p->pgid == (uint64_t)-(int64_t)pid;
    if (p->sid && p->state != THREAD_DEAD && match) {
      found = true;
      if (terminal || !self->euid || self->uid == p->uid || self->euid == p->uid ||
          self->euid == p->euid || (sig == SIGCONT && self->sid == p->sid)) {
        allowed = true;
        signal_queue(p,sig);
      }
    }
    p = p->next;
  } while (p != ready_queue);
  return allowed ? 0 : found ? -EPERM : -ESRCH;
}

static bool wait_match(int64_t wanted, thread_t *parent, uint64_t pid, uint64_t ppid, uint64_t pgid) {
  return ppid == parent->id && (wanted == -1 || (wanted > 0 && (uint64_t)wanted == pid) ||
         (wanted == 0 && parent->pgid == pgid) || (wanted < -1 && (uint64_t)-wanted == pgid));
}

int scheduler_waitpid(uint64_t target_pid, int *status_out, int options) {
  thread_t *cur = get_current_thread();
  if (!cur) return -1;

  while (1) {
    uint64_t iflags = spinlock_acquire_irqsave(&sched_lock);
    // 1. Check if any dead record matches
    for (int r = 0; r < MAX_DEAD_RECORDS; r++) {
      if (dead_records[r].active) {
        bool match = wait_match(target_pid,cur,dead_records[r].pid,dead_records[r].parent_id,
                                dead_records[r].pgid);
        if (match) {
          uint64_t reaped_pid = dead_records[r].pid;
          int status = dead_records[r].status;
          dead_records[r].active = 0;
          spinlock_release_irqrestore(&sched_lock, iflags);
          if (status_out) {
            *status_out = status;
          }
          return (int)reaped_pid;
        }
      }
    }

    // 2. Check if matching child is still in ready_queue
    bool child_found = false;
    if (ready_queue) {
      thread_t *t = ready_queue;
      do {
        if (wait_match(target_pid,cur,t->id,t->parent_id,t->pgid)) {
          child_found = true;
          int status = 0;
          if ((options & 2) && t->stop_event) {
            status = (t->stop_event << 8) | 127;
            t->stop_event = 0;
          } else if ((options & 8) && t->continue_event) {
            status = 0xffff;
            t->continue_event = 0;
          }
          if (status) {
            int pid = t->id;
            spinlock_release_irqrestore(&sched_lock, iflags);
            if (status_out) *status_out = status;
            return pid;
          }
        }
        t = t->next;
      } while (t && t != ready_queue);
    }

    if (!child_found) {
      spinlock_release_irqrestore(&sched_lock, iflags);
      return -10; // -ECHILD
    }

    // Child is running. If WNOHANG (options & 1), return 0 immediately.
    if (options & 1) {
      spinlock_release_irqrestore(&sched_lock, iflags);
      return 0;
    }

    if (cur->sig_pending & ~cur->sig_mask) {
      spinlock_release_irqrestore(&sched_lock, iflags);
      return -EINTR;
    }
    // Yield and wait for child to terminate
    spinlock_release_irqrestore(&sched_lock, iflags);
    schedule();
  }
}

void thread_sleep(uint64_t ticks) {
  if (ticks == 0) {
    schedule();
    return;
  }
  uint64_t iflags = save_interrupts_and_disable();
  spinlock_acquire(&sched_lock);
  thread_t *cur = current_thread;
  if (cur) {
    cur->wake_ticks = timer_get_ticks() + ticks;
    cur->state = THREAD_BLOCKED;
  }
  spinlock_release(&sched_lock);
  restore_interrupts(iflags);
  schedule();
}

void schedule() {
  uint64_t iflags = save_interrupts_and_disable();
  spinlock_acquire(&sched_lock);
  if (!current_thread || !ready_queue) {
    spinlock_release(&sched_lock);
    restore_interrupts(iflags);
    return;
  }

  // Wake any sleeping threads whose timer has elapsed
  uint64_t now_ticks = timer_get_ticks();
  thread_t *t = ready_queue;
  do {
    if (t->state == THREAD_BLOCKED && t->wake_ticks > 0 && now_ticks >= t->wake_ticks) {
      t->state = THREAD_READY;
      t->wake_ticks = 0;
    }
    t = t->next;
  } while (t && t != ready_queue);

  thread_t *old_thread = current_thread;
  thread_t *next_thread = NULL;
  thread_t *idle_cand = NULL;
  
  thread_t *curr = old_thread->next;
  do {
      if (curr->state == THREAD_READY && !curr->stopped) {
          if (strcmp(curr->name, "idle") == 0) {
              if (!idle_cand) idle_cand = curr;
          } else {
              next_thread = curr;
              break;
          }
      }
      curr = curr->next;
  } while (curr != old_thread->next);

  if (!next_thread && idle_cand) {
      next_thread = idle_cand;
  }

  if (!next_thread) {
      if ((old_thread->state == THREAD_RUNNING || old_thread->state == THREAD_READY) && !old_thread->stopped && strcmp(old_thread->name, "idle") != 0) {
          next_thread = old_thread;
      } else {
          curr = old_thread->next;
          do {
              if (!curr->stopped && (curr->state == THREAD_READY || curr->state == THREAD_RUNNING)) {
                  next_thread = curr; break;
              }
              curr = curr->next;
          } while (curr != old_thread->next);
          if (!next_thread) {
              if (!old_thread->stopped && (old_thread->state == THREAD_RUNNING || old_thread->state == THREAD_READY)) {
                  next_thread = old_thread;
              } else {
                  panic("Scheduler: No runnable threads!", NULL);
              }
          }
      }
  }

  if (old_thread != next_thread) {
    if (old_thread->state == THREAD_RUNNING) old_thread->state = THREAD_READY;
    if (next_thread->state == THREAD_READY) next_thread->state = THREAD_RUNNING;
    current_thread = next_thread;
    if (next_thread->stack) tss_set_stack((uint64_t)next_thread->stack + KERNEL_STACK_SIZE);
    // Userspace uses SSE even though the kernel is built without it
    __asm__ volatile("fxsave64 %0" : "=m"(old_thread->fpu_state));
    __asm__ volatile("fxrstor64 %0" : : "m"(next_thread->fpu_state));

    spinlock_release(&sched_lock);
    thread_switch(old_thread, next_thread);
    scheduler_reap_dead(get_current_thread());
    restore_interrupts(iflags);
  } else {
    spinlock_release(&sched_lock);
    restore_interrupts(iflags);
  }
}

void scheduler_print_threads() {
    disable_interrupts();
    if (!ready_queue) {
        klog_print_str("No threads in ready queue.\n", true);
        enable_interrupts();
        return;
    }

    klog_print_str("PID\tState\n", true);
    klog_print_str("---\t-----\n", true);

    thread_t *curr = ready_queue;
    do {
        char buf[64];
        char *state_str = "UNKNOWN";
        switch(curr->state) {
            case THREAD_RUNNING: state_str = "RUNNING"; break;
            case THREAD_READY:   state_str = "READY"; break;
            case THREAD_BLOCKED: state_str = "BLOCKED"; break;
            case THREAD_DEAD:    state_str = "DEAD"; break;
        }
        
        ksprintf(buf, "%d\t%s\n", (int)curr->id, state_str);
        klog_print_str(buf, true);

        curr = curr->next;
    } while (curr != ready_queue);
    
    enable_interrupts();
}
