#include "tty.h"
#include "devfs.h"
#include "errno.h"
#include "event.h"
#include "fb.h" // Include framebuffer header
#include "heap.h"
#include "keyboard.h"
#include "kstring.h"
#include "log.h" // For klog_putchar, klog_print_str
#include "scheduler.h"
#include "vfs.h"
#include "thread.h"
#include "signal.h"
#include <stdint.h>
#include <string.h>

// console_x, console_y are extern from log.h
// console_cols, console_rows, char_width, char_height are also implicitly managed by klog_putchar
// Only foreground/background colors remain local state for this TTY instance if needed,
// but for now, we'll let log.c manage colors.

uint32_t tty_read(vfs_node_t *node, uint64_t offset, uint32_t size,
                  uint8_t *buffer) {
  (void)node;
  (void)offset;

  if (!buffer || size == 0) {
    return 0;
  }

  thread_t *cur = get_current_thread();
  while (console_focus && console_focus != cur && !tty_foreground_group) {
    if (cur && (cur->sig_pending & ~cur->sig_mask)) return (uint32_t)-EINTR;
    thread_sleep(1);
  }
  return console_read(node,offset,size,buffer);
}

uint32_t tty_write(vfs_node_t *node, uint64_t offset, uint32_t size,
                   uint8_t *buffer) {
  (void)node;
  (void)offset;
  if (!buffer || size == 0) return 0;

  // klog_write safely writes exact buffer length without assuming null-termination
  klog_write((const char *)buffer, size, true);
  
  return size;
}

void tty_init() {
  vfs_node_t *tty = vfs_resolve_path(vfs_root, "/dev/tty");
  if (tty) {
    tty->read = tty_read;
    tty->write = tty_write;
    klog(LOG_INFO, "TTY: /dev/tty handlers registered.");
  } else {
    klog(LOG_ERROR, "TTY: Failed to resolve /dev/tty. This should have been created by KyroFS.");
  }
}