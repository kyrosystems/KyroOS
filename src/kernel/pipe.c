#include "pipe.h"
#include "vfs.h"
#include "errno.h"
#include "heap.h"
#include "kstring.h"
#include "log.h"
#include "scheduler.h"
#include "signal.h"


// Child exits record SIGCHLD even after a successful wait. Its default
// disposition is ignore, so it must not poison later blocking pipe I/O.
static int interrupted(thread_t *t) {
  if (!t || t->state == THREAD_DEAD) return 1;
  uint32_t pending = t->sig_pending & ~t->sig_mask;
  if (t->sig_handlers[SIGCHLD] == SIG_DFL) pending &= ~(1u << SIGCHLD);
  while (pending) {
    unsigned sig = __builtin_ctz(pending);
    if (t->sig_handlers[sig] != SIG_IGN) return 1;
    pending &= pending - 1;
  }
  return 0;
}

pipe_t *pipe_create(void) {
  pipe_t *pipe = kmalloc(sizeof(pipe_t));
  if (!pipe) {
    return NULL;
  }

  pipe->inode = vfs_get_next_inode();
  pipe->read_pos = 0;
  pipe->write_pos = 0;
  pipe->data_size = 0;
  spinlock_init(&pipe->lock);
  waitqueue_init(&pipe->read_queue);
  waitqueue_init(&pipe->write_queue);
  pipe->read_closed = 0;
  pipe->write_closed = 0;

  return pipe;
}

void pipe_destroy(pipe_t *pipe) {
  if (!pipe)
    return;

  // Wake up all waiting threads
  waitqueue_wakeup_all(&pipe->read_queue);
  waitqueue_wakeup_all(&pipe->write_queue);

  kfree(pipe);
}

long pipe_read(pipe_t *pipe, void *buf, size_t count) {
  if (!pipe || !buf) {
    return -EINVAL;
  }
  if (count == 0) {
    return 0;
  }

  spinlock_acquire(&pipe->lock);

  // Wait while pipe is empty and write end is still open
  while (pipe->data_size == 0 && !pipe->write_closed && !pipe->read_closed) {
    thread_t *current = get_current_thread();
    if (interrupted(current)) {
      spinlock_release(&pipe->lock);
      return -EINTR;
    }
    waitqueue_add(&pipe->read_queue, current);
    spinlock_release(&pipe->lock);
    schedule(); // Block until data available
    spinlock_acquire(&pipe->lock);
    current = get_current_thread();
    if (interrupted(current)) {
      spinlock_release(&pipe->lock);
      return -EINTR;
    }
  }

  if (pipe->read_closed) {
    spinlock_release(&pipe->lock);
    return -EBADF;
  }

  // Check if pipe is empty and write end closed (EOF)
  if (pipe->data_size == 0 && pipe->write_closed) {
    spinlock_release(&pipe->lock);
    return 0; // EOF
  }

  size_t bytes_read = count < pipe->data_size ? count : pipe->data_size;
  size_t first = PIPE_BUF_SIZE - pipe->read_pos;
  if (first > bytes_read) first = bytes_read;
  memcpy(buf, pipe->buffer + pipe->read_pos, first);
  if (first < bytes_read)
    memcpy((uint8_t *)buf + first, pipe->buffer, bytes_read - first);
  pipe->read_pos = (pipe->read_pos + bytes_read) % PIPE_BUF_SIZE;
  pipe->data_size -= bytes_read;

  // Writers may be waiting for different amounts of room for atomic writes.
  waitqueue_wakeup_all(&pipe->write_queue);
  if (pipe->data_size) waitqueue_wakeup_one(&pipe->read_queue);

  spinlock_release(&pipe->lock);
  return bytes_read;
}

long pipe_write(pipe_t *pipe, const void *buf, size_t count) {
  if (!pipe || !buf) {
    return -EINVAL;
  }

  spinlock_acquire(&pipe->lock);

  // Check if read end is closed
  if (pipe->read_closed) {
    spinlock_release(&pipe->lock);
    return -EPIPE; // Broken pipe
  }

  // Reserve enough room for writes up to PIPE_BUF_SIZE in one operation.
  size_t needed = count <= PIPE_BUF_SIZE ? count : 1;
  long bytes_written = 0;
  const uint8_t *src = (const uint8_t *)buf;

  while (bytes_written < (long)count) {
    while (PIPE_BUF_SIZE - pipe->data_size < needed && !pipe->read_closed && !pipe->write_closed) {
      thread_t *current = get_current_thread();
      if (interrupted(current)) {
        spinlock_release(&pipe->lock);
        return bytes_written > 0 ? bytes_written : -EINTR;
      }
      waitqueue_add(&pipe->write_queue, current);
      spinlock_release(&pipe->lock);
      schedule(); // Block until space available
      spinlock_acquire(&pipe->lock);
      current = get_current_thread();
      if (interrupted(current)) {
        spinlock_release(&pipe->lock);
        return bytes_written > 0 ? bytes_written : -EINTR;
      }
    }

    // Check if read or write end closed
    if (pipe->read_closed || pipe->write_closed) {
      spinlock_release(&pipe->lock);
      return bytes_written > 0 ? bytes_written : (long)-EPIPE;
    }

    size_t chunk = count - bytes_written;
    if (chunk > PIPE_BUF_SIZE - pipe->data_size)
      chunk = PIPE_BUF_SIZE - pipe->data_size;
    size_t first = PIPE_BUF_SIZE - pipe->write_pos;
    if (first > chunk) first = chunk;
    memcpy(pipe->buffer + pipe->write_pos, src + bytes_written, first);
    if (first < chunk)
      memcpy(pipe->buffer, src + bytes_written + first, chunk - first);
    pipe->write_pos = (pipe->write_pos + chunk) % PIPE_BUF_SIZE;
    bytes_written += chunk;
    pipe->data_size += chunk;
    // A large write can block again before returning. Wake the reader now.
    waitqueue_wakeup_one(&pipe->read_queue);
  }

  spinlock_release(&pipe->lock);
  return bytes_written;
}

void pipe_close_read(pipe_t *pipe) {
  if (!pipe)
    return;

  spinlock_acquire(&pipe->lock);
  pipe->read_closed = 1;

  // Wake up all waiting writers (they'll get EPIPE)
  waitqueue_wakeup_all(&pipe->write_queue);

  spinlock_release(&pipe->lock);
}

void pipe_close_write(pipe_t *pipe) {
  if (!pipe)
    return;

  spinlock_acquire(&pipe->lock);
  pipe->write_closed = 1;

  // Wake up all waiting readers (they'll get EOF)
  waitqueue_wakeup_all(&pipe->read_queue);

  spinlock_release(&pipe->lock);
}

void pipe_close_end(pipe_t *pipe, int is_write) {
  if (!pipe)
    return;
  int should_destroy = 0;
  spinlock_acquire(&pipe->lock);
  if (is_write) {
    if (!pipe->write_closed) {
      pipe->write_closed = 1;
      waitqueue_wakeup_all(&pipe->read_queue);
      if (pipe->read_closed) {
        should_destroy = 1;
      }
    }
  } else {
    if (!pipe->read_closed) {
      pipe->read_closed = 1;
      waitqueue_wakeup_all(&pipe->write_queue);
      if (pipe->write_closed) {
        should_destroy = 1;
      }
    }
  }
  spinlock_release(&pipe->lock);
  if (should_destroy) {
    pipe_destroy(pipe);
  }
}

