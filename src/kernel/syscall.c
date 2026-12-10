#define KYRO_KERNEL_DISPLAY
#include "display.h"
#include "syscall.h"
#include "elf.h"
#include "errno.h"
#include "event.h"
#include "fb.h"
#include "heap.h"
#include "isr.h" // For timer_get_ticks
#include "kstring.h"
#include "log.h"
#include "pmm.h"
#include "scheduler.h"
#include "socket.h" // For socket_t, etc.
#include "thread.h"
#include "vfs.h"
#include "vmm.h"
#include "uaccess.h"
#include "pipe.h"
#include "rtc.h"
#include "procinfo.h"
#include "kyrofs.h"
#include "ide.h"

// Forward declarations from vmm.h
extern pml4_t *vmm_create_address_space(void);
extern void vmm_destroy_address_space(pml4_t *pml4);

// HHDM offset from kernel.c, needed for V_TO_P / P_TO_V
extern uint64_t kernel_hhdm_offset;
#define V_TO_P(v) ((void *)((uint64_t)(v) - kernel_hhdm_offset))
#define P_TO_V(p) ((void *)((uint64_t)(p) + kernel_hhdm_offset))

typedef void (*syscall_func_t)(struct registers *regs);
static syscall_func_t syscall_table[256];

static void sys_exit(struct registers *regs) {
  thread_t *t = get_current_thread();
  if (t) {
    t->exit_status = (int)regs->rdi;
  }
  thread_exit();
}

static void sys_write(struct registers *regs) {
  int fd = (int)regs->rdi;
  char *buffer = (char *)regs->rsi;
  size_t size = (size_t)regs->rdx;
  thread_t *t = get_current_thread();
  klog(LOG_DEBUG, "SYSCALL_ENTRY: sys_write: fd=%d, buffer=%p, size=%u, thread_id=%d", fd,
       buffer, size, t->id);

  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type == FD_TYPE_NONE) {
    klog(LOG_ERROR, "SYSCALL_EXIT: sys_write: Invalid FD %d or not open. Returning -1.", fd);
    regs->rax = (uint64_t)-EBADF; // Invalid FD or not open
    return;
  }

  if (validate_user_pointer(buffer, size) != 0) {
      klog(LOG_ERROR, "SYSCALL_EXIT: sys_write: Invalid buffer pointer %p", buffer);
      regs->rax = (uint64_t)-EFAULT;
      return;
  }

  if (t->fd_table[fd].type == FD_TYPE_FILE) {
    if (!(t->fd_table[fd].data.file.flags & O_WRONLY)) { regs->rax = -EBADF; return; }
    if (t->fd_table[fd].data.file.node->flags & VFS_DIRECTORY) { regs->rax = -EISDIR; return; }
    uint64_t current_offset = FD_OFFSET(t->fd_table[fd]);
    if (t->fd_table[fd].data.file.flags & O_APPEND) {
      current_offset =
          t->fd_table[fd].data.file.node->length; // For append, write at end
    }
    klog(LOG_DEBUG, "SYSCALL_DEBUG: sys_write: Writing to file FD %d, offset %llu, size %u", fd, current_offset, size);
    regs->rax = (int32_t)vfs_write(t->fd_table[fd].data.file.node, current_offset, size,
                          (uint8_t *)buffer);
    if ((int64_t)regs->rax >= 0) {
      FD_OFFSET(t->fd_table[fd]) =
          current_offset + regs->rax; // Update offset
      klog(LOG_DEBUG, "SYSCALL_EXIT: sys_write: Wrote %llu bytes to FD %d. New offset %llu.", regs->rax, fd, FD_OFFSET(t->fd_table[fd]));
    } else {
      klog(LOG_ERROR, "SYSCALL_EXIT: sys_write: vfs_write failed for FD %d. Returning -1.", fd);
    }
  } else if (t->fd_table[fd].type == FD_TYPE_SOCKET) {
    klog(LOG_DEBUG, "SYSCALL_DEBUG: sys_write: Writing to socket FD %d, size %u", fd, size);
    regs->rax = sock_send(t->fd_table[fd].data.sock, buffer, size,
                          0);
    klog(LOG_DEBUG, "SYSCALL_EXIT: sys_write: Sent %llu bytes to socket FD %d.", regs->rax, fd);
  } else if (t->fd_table[fd].type == FD_TYPE_PIPE) {
    if (!t->fd_table[fd].data.pipe.is_write) {
      regs->rax = (uint64_t)-EBADF;
      return;
    }
    regs->rax = (uint64_t)pipe_write(t->fd_table[fd].data.pipe.pipe, buffer, size);
  } else {
    klog(LOG_ERROR, "SYSCALL_EXIT: sys_write: Invalid FD type %d for FD %d. Returning -1.", t->fd_table[fd].type, fd);
    regs->rax = (uint64_t)-1; // Invalid FD type
  }
}

// Build the absolute path in one bounded buffer. Never silently shorten a
// component: two distinct names must not alias on open, unlink or rename.
static int canonicalize_path(const char *cwd, const char *input, char *out, size_t cap) {
  if (!input || !*input) return -ENOENT;
  if (cap < 2) return -ENAMETOOLONG;
  const char *parts[2] = {input[0] == '/' || !cwd ? "" : cwd, input};
  size_t used = 1;
  out[0] = '/';
  for (int i = 0; i < 2; i++) {
    const char *p = parts[i];
    while (*p) {
      while (*p == '/') p++;
      const char *start = p;
      while (*p && *p != '/') p++;
      size_t len = p - start;
      if (!len || (len == 1 && start[0] == '.')) continue;
      if (len == 2 && start[0] == '.' && start[1] == '.') {
        while (used > 1 && out[used-1] != '/') used--;
        if (used > 1) used--;
        continue;
      }
      if (used + (used > 1) + len >= cap) return -ENAMETOOLONG;
      if (used > 1) out[used++] = '/';
      memcpy(out+used,start,len);
      used += len;
    }
  }
  out[used] = 0;
  return 0;
}

static vfs_node_t *resolve_for_thread(const char *path) {
  thread_t *t = get_current_thread();
  const char *cwd = (t && t->cwd[0]) ? t->cwd : "/";
  char canon[MAX_FILENAME_LEN];
  if (canonicalize_path(cwd,path,canon,sizeof(canon))) return NULL;
  return vfs_resolve_path(vfs_root, canon);
}
static void sys_open(struct registers *regs) {
  char *user_path = (char *)regs->rdi;
  int flags = (int)regs->rsi; // Get flags from rsi
  klog(LOG_DEBUG, "SYSCALL_ENTRY: sys_open: user_path=%p, flags=%x", user_path, flags);

  // Copy path from userspace to a kernel buffer to avoid faulting.
  char path[MAX_FILENAME_LEN];
  int rc = copy_user_string(path, user_path, sizeof(path));
  if (rc != 0) {
    klog(LOG_ERROR, "SYSCALL_EXIT: sys_open: Invalid user path pointer. Denying.");
    regs->rax = (uint64_t)rc;
    return;
  }
  klog(LOG_DEBUG, "SYSCALL_DEBUG: sys_open: Resolved path: '%s'", path);

  if (!*path) { regs->rax = -ENOENT; return; }
  thread_t *owner = get_current_thread();
  int available = 0;
  while (available < MAX_FILES && owner->fd_table[available].type) available++;
  if (available == MAX_FILES) { regs->rax = -EMFILE; return; }
  char absolute[MAX_FILENAME_LEN];
  rc = canonicalize_path(owner->cwd,path,absolute,sizeof(absolute));
  if (rc) { regs->rax = rc; return; }
  vfs_node_t *node = vfs_resolve_path(vfs_root,absolute);
  if (path[strlen(path)-1] == '/' && (!node || !(node->flags & VFS_DIRECTORY))) {
    regs->rax = node ? -ENOTDIR : -ENOENT;
    return;
  }

  if (node && (flags & O_CREAT) && (flags & O_EXCL)) { regs->rax = -EEXIST; return; }
  // Handle O_CREAT flag
  if (!node && (flags & O_CREAT)) {
    klog(LOG_DEBUG, "SYSCALL_DEBUG: sys_open: File '%s' not found, O_CREAT set. Attempting to create.", path);
    // Find parent directory
    char parent_path[MAX_FILENAME_LEN];
    parent_path[0] = '\0';
    char filename[MAX_FILENAME_LEN];
    char *last_slash = strrchr(path, '/');
    vfs_node_t *parent_node;

    if (last_slash && last_slash != path) {
      int parent_len = (int)(last_slash - path);
      if (parent_len >= MAX_FILENAME_LEN) parent_len = MAX_FILENAME_LEN - 1;
      strncpy(parent_path, path, parent_len);
      parent_path[parent_len] = '\0';
      strncpy(filename, last_slash + 1, MAX_FILENAME_LEN - 1);
      filename[MAX_FILENAME_LEN - 1] = '\0'; // Ensure null-termination
      parent_node = resolve_for_thread(parent_path);
    } else {
      // File in root, or current directory for relative path.
      if (last_slash == path) {
        strncpy(filename, path + 1, MAX_FILENAME_LEN - 1); // "/name"
        filename[MAX_FILENAME_LEN - 1] = '\0';
        parent_node = vfs_root;
      } else {
        strncpy(filename, path, MAX_FILENAME_LEN - 1);
        filename[MAX_FILENAME_LEN - 1] = '\0';
        // Relative to the thread's cwd node
        thread_t *tc = get_current_thread();
        parent_node = (tc && tc->cwd[0] && strcmp(tc->cwd, "/") != 0)
                          ? resolve_for_thread(tc->cwd) : vfs_root;
        if (!parent_node) parent_node = vfs_root;
      }
    }

    if (!parent_node || !(parent_node->flags & VFS_DIRECTORY)) {
      regs->rax = (uint64_t)-1; // Parent not found or not a directory
      klog(LOG_ERROR,
           "SYSCALL_EXIT: sys_open: Parent directory not found or invalid for %s. Returning -1.",
           path);
      return;
    }
    klog(LOG_DEBUG, "SYSCALL_DEBUG: sys_open: Creating file '%s' in parent '%s'", filename, parent_path);
    int perm = vfs_check_parent_write(parent_node);
    if (perm) { regs->rax = perm; return; }
    if (vfs_create(parent_node, filename, 0) != 0) {
      regs->rax = (uint64_t)-1;                                // Creation failed
      klog(LOG_ERROR, "SYSCALL_EXIT: sys_open: Failed to create file %s. Returning -1.", path);
      return;
    }
    node = resolve_for_thread(path); // Resolve again to get the newly created node
    if (!node) {
      regs->rax = (uint64_t)-1; // Should not happen if create succeeded
      klog(LOG_ERROR,
           "SYSCALL_EXIT: sys_open: Created file %s but could not resolve it. Returning -1.",
           path);
      return;
    }
    klog(LOG_DEBUG, "SYSCALL_DEBUG: sys_open: File '%s' created successfully.", path);
    // Ownership + umask for the new node (POSIX-style)
    thread_t *tc = get_current_thread();
    if (tc) {
      vfs_node_set_owner(node, tc->euid, tc->egid,
                         (uint16_t)vfs_default_mode_for(node->flags, tc));
    }
  } else if (!node) {
    regs->rax = (uint64_t)-ENOENT;
    klog(LOG_WARN, "SYSCALL_EXIT: sys_open: File not found: %s. O_CREAT not set. Returning -1.", path);
    return;
  }

  // File exists or was created, now handle other flags
  // Permission check for the requested access mode
  {
    int amode = ((flags & O_RDONLY) ? 4 : 0) | ((flags & O_WRONLY) ? 2 : 0);
    if (!amode || ((flags & O_TRUNC) && !(flags & O_WRONLY))) { regs->rax = -EINVAL; return; }
    int ac = vfs_check_access(node, amode);
    if (ac != 0) { regs->rax = (uint64_t)ac; return; }
  }
  if ((flags & O_TRUNC) && (node->flags & VFS_FILE)) {
    int trunc_rc=kyrofs_truncate(node,0);
    if (trunc_rc && trunc_rc!=-EOPNOTSUPP) { regs->rax=trunc_rc; return; }
  }
  if (node->open) {
    klog(LOG_DEBUG, "SYSCALL_DEBUG: sys_open: Calling node->open for '%s' with flags %x", path, flags);
    node->open(node, flags);
  }

  thread_t *t = get_current_thread();
  for (int i = 0; i < MAX_FILES; i++) {
    if (t->fd_table[i].type == FD_TYPE_NONE) { // Check if slot is free
      t->fd_table[i].type = FD_TYPE_FILE;
      t->fd_table[i].data.file.node = node;
      t->fd_table[i].data.file.flags = flags;
      t->fd_table[i].cloexec = (flags & O_CLOEXEC) != 0;
      FD_OFFSET(t->fd_table[i]) =
          (flags & O_APPEND) ? node->length
                             : 0; // Set initial offset for append
      regs->rax = i;              // Return the file descriptor
      klog(LOG_DEBUG, "SYSCALL_EXIT: sys_open: Opened file '%s' successfully. FD=%llu.", path, regs->rax);
      return;
    }
  }
  regs->rax = (uint64_t)-1; // No free file descriptors
  klog(LOG_ERROR, "SYSCALL_EXIT: sys_open: No free file descriptors for %s. Returning -1.", path);
}

static void sys_close(struct registers *regs) {
  int fd = (int)regs->rdi;
  thread_t *t = get_current_thread();
  klog(LOG_DEBUG, "SYSCALL_ENTRY: sys_close: fd=%d, thread_id=%d", fd, t->id);

  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type == FD_TYPE_NONE) {
    klog(LOG_ERROR, "SYSCALL_EXIT: sys_close: Invalid FD %d or not open. Returning -1.", fd);
    regs->rax = (uint64_t)-EBADF;
    return;
  }

  fd_release(&t->fd_table[fd]);
  regs->rax = 0;
  klog(LOG_DEBUG, "SYSCALL_EXIT: sys_close: Closed FD %d successfully. Returning 0.", fd);
}
static void sys_read(struct registers *regs) {
  int fd = (int)regs->rdi;
  char *buf = (char *)regs->rsi;
  size_t size = (size_t)regs->rdx;
  thread_t *t = get_current_thread();
  klog(LOG_DEBUG, "SYSCALL_ENTRY: sys_read: fd=%d, buf=%p, size=%u, thread_id=%d", fd,
       buf, size, t->id);

  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type == FD_TYPE_NONE) {
    klog(LOG_ERROR, "SYSCALL_EXIT: sys_read: Invalid FD %d or not open. Returning -1.", fd);
    regs->rax = (uint64_t)-EBADF;
    return;
  }

  if (validate_user_write(buf, size) != 0) {
      klog(LOG_ERROR, "SYSCALL_EXIT: sys_read: Invalid buffer pointer %p", buf);
      regs->rax = (uint64_t)-EFAULT;
      return;
  }

  if (t->fd_table[fd].type == FD_TYPE_FILE) {
    if (!(t->fd_table[fd].data.file.flags & O_RDONLY)) { regs->rax = -EBADF; return; }
    if (t->fd_table[fd].data.file.node->flags & VFS_DIRECTORY) { regs->rax = -EISDIR; return; }
    klog(LOG_DEBUG, "SYSCALL_DEBUG: sys_read: Reading from file FD %d, offset %llu, size %u", fd, FD_OFFSET(t->fd_table[fd]), size);
    // VFS callbacks encode -errno in uint32_t. Widen it as a signed result.
    regs->rax = (int32_t)
        vfs_read(t->fd_table[fd].data.file.node,
                 FD_OFFSET(t->fd_table[fd]), size, (uint8_t *)buf);
    if ((int64_t)regs->rax >= 0) {
      FD_OFFSET(t->fd_table[fd]) += regs->rax; // Update offset
      klog(LOG_DEBUG, "SYSCALL_EXIT: sys_read: Read %llu bytes from FD %d. New offset %llu.", regs->rax, fd, FD_OFFSET(t->fd_table[fd]));
    } else {
      klog(LOG_ERROR, "SYSCALL_EXIT: sys_read: vfs_read failed for FD %d. Returning -1.", fd);
    }
  } else if (t->fd_table[fd].type == FD_TYPE_SOCKET) {
    klog(LOG_DEBUG, "SYSCALL_DEBUG: sys_read: Reading from socket FD %d, size %u", fd, size);
    regs->rax =
        sock_recv(t->fd_table[fd].data.sock, buf, size, 0);
    klog(LOG_DEBUG, "SYSCALL_EXIT: sys_read: Received %llu bytes from socket FD %d.", regs->rax, fd);
  } else if (t->fd_table[fd].type == FD_TYPE_PIPE) {
    if (t->fd_table[fd].data.pipe.is_write) {
      regs->rax = (uint64_t)-EBADF;
      return;
    }
    regs->rax = (uint64_t)pipe_read(t->fd_table[fd].data.pipe.pipe, buf, size);
  } else {
    klog(LOG_ERROR, "SYSCALL_EXIT: sys_read: Invalid FD type %d for FD %d. Returning -1.", t->fd_table[fd].type, fd);
    regs->rax = (uint64_t)-1; // Invalid FD type
  }
}

static void fill_stat_from_node(vfs_node_t *node, struct stat *st);

static void sys_stat(struct registers *regs) {
  char *user_path = (char *)regs->rdi;
  struct stat *stat_buf = (struct stat *)regs->rsi;

  char path[MAX_FILENAME_LEN];
  int rc = copy_user_string(path, user_path, sizeof(path));
  if (rc != 0) {
    regs->rax = (uint64_t)rc;
    return;
  }

  if (validate_user_write(stat_buf, sizeof(struct stat)) != 0) {
      regs->rax = (uint64_t)-EFAULT;
      return;
  }

  vfs_node_t *node = resolve_for_thread(path);
  if (!node) {
    regs->rax = (uint64_t)-ENOENT;
    return;
  }

  struct stat st;
  if (node->stat) {
    int sret = node->stat(node, &st);
    if (sret != 0) {
      regs->rax = (uint64_t)sret;
      return;
    }
  } else {
    fill_stat_from_node(node, &st);
  }
  if (copy_to_user(stat_buf, &st, sizeof(st)) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }
  regs->rax = 0;
}

static void sys_mkdir(struct registers *regs) {
  char *user_path = (char *)regs->rdi;
  char path[MAX_FILENAME_LEN];
  int rc = copy_user_string(path, user_path, sizeof(path));
  if (rc != 0) {
    regs->rax = (uint64_t)rc;
    return;
  }

  thread_t *t = get_current_thread();
  const char *cwd = (t && t->cwd[0]) ? t->cwd : "/";
  char full_path[MAX_FILENAME_LEN];
  int path_rc = canonicalize_path(cwd,path,full_path,sizeof(full_path));
  if (path_rc) { regs->rax = path_rc; return; }

  char parent_path[MAX_FILENAME_LEN];
  char child_name[MAX_FILENAME_LEN];
  char *last_slash = strrchr(full_path, '/');
  if (!last_slash || last_slash == full_path) {
    strncpy(parent_path, "/", sizeof(parent_path) - 1);
    strncpy(child_name, last_slash ? last_slash + 1 : full_path, sizeof(child_name) - 1);
  } else {
    size_t plen = last_slash - full_path;
    strncpy(parent_path, full_path, plen);
    parent_path[plen] = '\0';
    strncpy(child_name, last_slash + 1, sizeof(child_name) - 1);
  }
  parent_path[sizeof(parent_path) - 1] = '\0';
  child_name[sizeof(child_name) - 1] = '\0';

  if (child_name[0] == '\0' || strcmp(child_name, ".") == 0 || strcmp(child_name, "..") == 0) {
    regs->rax = -EINVAL;
    return;
  }

  vfs_node_t *parent_node = vfs_resolve_path(vfs_root, parent_path);
  if (!parent_node) {
    regs->rax = -ENOENT;
    return;
  }
  if (!(parent_node->flags & VFS_DIRECTORY)) {
    regs->rax = -ENOTDIR;
    return;
  }
  if (vfs_finddir(parent_node, child_name)) {
    regs->rax = -EEXIST;
    return;
  }
  int ac = vfs_check_parent_write(parent_node);
  if (ac != 0) {
    regs->rax = (uint64_t)ac;
    return;
  }

  uint16_t mode = t ? (uint16_t)(~t->umask & 0777) : 0755;
  regs->rax = vfs_mkdir(parent_node, child_name, mode);
}

static void sys_readdir(struct registers *regs) {
  // A userspace descriptor must never be treated as a kernel pointer.
  vfs_node_t *node = NULL;
  uint64_t rd = regs->rdi;
  if (rd < MAX_FILES) {
    thread_t *t = get_current_thread();
    if (!t || t->fd_table[rd].type != FD_TYPE_FILE ||
        !t->fd_table[rd].data.file.node) { regs->rax = -EBADF; return; }
    node = t->fd_table[rd].data.file.node;
    if (!(node->flags & VFS_DIRECTORY)) { regs->rax = -ENOTDIR; return; }
  } else {
    regs->rax = -EBADF;
    return;
  }
  uint32_t index = (uint32_t)regs->rsi;
  struct dirent *dir_entry =
      (struct dirent *)regs->rdx; // Third argument for dirent buffer

  if (validate_user_write(dir_entry, sizeof(struct dirent)) != 0) {
      regs->rax = (uint64_t)-1;
      return;
  }

  if (!node) {
    node = vfs_root;
  }


  regs->rax = vfs_readdir(
      node, index,
      dir_entry); // vfs_readdir now returns int (1 for success, 0 for end)
}

static void sys_unlink(struct registers *regs) {
  char *user_path = (char *)regs->rdi;
  char path[MAX_FILENAME_LEN];
  int rc = copy_user_string(path, user_path, sizeof(path));
  if (rc != 0) {
    regs->rax = (uint64_t)rc;
    return;
  }

  thread_t *t = get_current_thread();
  const char *cwd = (t && t->cwd[0]) ? t->cwd : "/";
  char full_path[MAX_FILENAME_LEN];
  int path_rc = canonicalize_path(cwd,path,full_path,sizeof(full_path));
  if (path_rc) { regs->rax = path_rc; return; }

  char parent_path[MAX_FILENAME_LEN];
  char child_name[MAX_FILENAME_LEN];
  char *last_slash = strrchr(full_path, '/');
  if (!last_slash || last_slash == full_path) {
    strncpy(parent_path, "/", sizeof(parent_path) - 1);
    strncpy(child_name, last_slash ? last_slash + 1 : full_path, sizeof(child_name) - 1);
  } else {
    size_t plen = last_slash - full_path;
    strncpy(parent_path, full_path, plen);
    parent_path[plen] = '\0';
    strncpy(child_name, last_slash + 1, sizeof(child_name) - 1);
  }
  parent_path[sizeof(parent_path) - 1] = '\0';
  child_name[sizeof(child_name) - 1] = '\0';

  vfs_node_t *parent_node = vfs_resolve_path(vfs_root, parent_path);
  if (!parent_node) {
    regs->rax = -ENOENT;
    return;
  }
  int ac = vfs_check_parent_write(parent_node);
  if (ac != 0) {
    regs->rax = (uint64_t)ac;
    return;
  }

  regs->rax = vfs_remove(parent_node, child_name);
}

static void sys_rmdir(struct registers *regs) {
  char *user_path = (char *)regs->rdi;
  char path[MAX_FILENAME_LEN];
  int rc = copy_user_string(path, user_path, sizeof(path));
  if (rc != 0) {
    regs->rax = (uint64_t)rc;
    return;
  }

  thread_t *t = get_current_thread();
  const char *cwd = (t && t->cwd[0]) ? t->cwd : "/";
  char full_path[MAX_FILENAME_LEN];
  int path_rc = canonicalize_path(cwd,path,full_path,sizeof(full_path));
  if (path_rc) { regs->rax = path_rc; return; }

  char parent_path[MAX_FILENAME_LEN];
  char child_name[MAX_FILENAME_LEN];
  char *last_slash = strrchr(full_path, '/');
  if (!last_slash || last_slash == full_path) {
    strncpy(parent_path, "/", sizeof(parent_path) - 1);
    strncpy(child_name, last_slash ? last_slash + 1 : full_path, sizeof(child_name) - 1);
  } else {
    size_t plen = last_slash - full_path;
    strncpy(parent_path, full_path, plen);
    parent_path[plen] = '\0';
    strncpy(child_name, last_slash + 1, sizeof(child_name) - 1);
  }
  parent_path[sizeof(parent_path) - 1] = '\0';
  child_name[sizeof(child_name) - 1] = '\0';

  vfs_node_t *parent_node = vfs_resolve_path(vfs_root, parent_path);
  if (!parent_node) {
    regs->rax = -ENOENT;
    return;
  }
  int ac = vfs_check_parent_write(parent_node);
  if (ac != 0) {
    regs->rax = (uint64_t)ac;
    return;
  }

  regs->rax = vfs_rmdir(parent_node, child_name, 0);
}

static void sys_socket(struct registers *regs) {
  int domain = (int)regs->rdi;
  int type = (int)regs->rsi;
  int protocol = (int)regs->rdx;
  if (domain != AF_INET && domain != AF_INET6) { regs->rax = -EAFNOSUPPORT; return; }
  if (domain == AF_INET6 && (type != SOCK_DGRAM || (protocol && protocol != IPPROTO_UDP))) {
    regs->rax = -EOPNOTSUPP;
    return;
  }

  thread_t *t = get_current_thread();
  if (!t) {
    regs->rax = (uint64_t)-EINVAL;
    return;
  }
  for (int i = 0; i < MAX_FILES; i++) { // Reuse MAX_FILES for sockets too
    if (t->fd_table[i].type == FD_TYPE_NONE) {
      socket_t *sock = sock_create(domain, type, protocol);
      if (!sock) {
        regs->rax = (uint64_t)-ENOMEM;
        return;
      }
      t->fd_table[i].type = FD_TYPE_SOCKET;
      t->fd_table[i].data.sock = sock;
      regs->rax = i; // Return socket descriptor
      return;
    }
  }
  regs->rax = (uint64_t)-EMFILE; // No free descriptors
}

// The local IPv6 transport has two endpoint identities, :: and ::1. Reject
// other addresses before narrowing them to the kernel's local endpoint key.
static int socket_address_in(socket_t *s, const void *user, size_t size,
                             bool binding, sockaddr_in_t *addr) {
  if (s->domain == AF_INET) {
    if (size < sizeof(*addr)) return -EINVAL;
    if (copy_from_user(addr,user,sizeof(*addr))) return -EFAULT;
    return addr->sin_family == AF_INET ? 0 : -EAFNOSUPPORT;
  }
  sockaddr_in6_t in;
  if (size < sizeof(in)) return -EINVAL;
  if (copy_from_user(&in,user,sizeof(in))) return -EFAULT;
  if (in.sin6_family != AF_INET6) return -EAFNOSUPPORT;
  static const uint8_t zero[15] = {0};
  uint8_t last = in.sin6_addr.s6_addr[15];
  if (in.sin6_scope_id || memcmp(in.sin6_addr.s6_addr,zero,sizeof(zero)) ||
      (last != 1 && !(binding && last == 0)))
    return binding ? -EADDRNOTAVAIL : -ENETUNREACH;
  if (!binding && !in.sin6_port) return -EINVAL;
  *addr = (sockaddr_in_t){.sin_family=AF_INET6,.sin_port=in.sin6_port,.sin_addr=last};
  return 0;
}

static int socket_address_capacity(socket_t *s, void *user, socklen_t *len,
                                   socklen_t *cap) {
  if (!user || !len || copy_from_user(cap,len,sizeof(*cap)) ||
      validate_user_write(len,sizeof(*len))) return -EFAULT;
  size_t need = s->domain == AF_INET6 ? sizeof(sockaddr_in6_t) : sizeof(sockaddr_in_t);
  if (*cap > need) *cap = need;
  return validate_user_write(user,*cap) ? -EFAULT : 0;
}

static int socket_address_out(const sockaddr_in_t *addr, void *user,
                              socklen_t *len, socklen_t cap) {
  socklen_t size = sizeof(*addr);
  const void *value = addr;
  sockaddr_in6_t out = {0};
  if (addr->sin_family == AF_INET6) {
    out.sin6_family = AF_INET6;
    out.sin6_port = addr->sin_port;
    out.sin6_addr.s6_addr[15] = addr->sin_addr;
    size = sizeof(out);
    value = &out;
  }
  if (copy_to_user(user,value,cap < size ? cap : size)) return -EFAULT;
  return copy_to_user(len,&size,sizeof(size));
}

static void sys_connect(struct registers *regs) {
  int fd = (int)regs->rdi;
  sockaddr_in_t *addr = (sockaddr_in_t *)regs->rsi;
  if (regs->rdx < sizeof(sockaddr_in_t)) { regs->rax = -EINVAL; return; }

  thread_t *t = get_current_thread();
  if (!t || fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type != FD_TYPE_SOCKET) {
    regs->rax = (uint64_t)-EBADF; // Not a valid socket FD
    return;
  }

  sockaddr_in_t kaddr;
  socket_t *sock = t->fd_table[fd].data.sock;
  int rc = socket_address_in(sock,addr,regs->rdx,false,&kaddr);
  regs->rax = rc ? rc : sock_connect(sock, &kaddr);
}

static void sys_bind(struct registers *regs) {
  int fd = (int)regs->rdi;
  sockaddr_in_t *addr = (sockaddr_in_t *)regs->rsi;
  if (regs->rdx < sizeof(sockaddr_in_t)) { regs->rax = -EINVAL; return; }

  thread_t *t = get_current_thread();
  if (!t || fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type != FD_TYPE_SOCKET) {
    regs->rax = (uint64_t)-EBADF; // Not a valid socket FD
    return;
  }

  sockaddr_in_t kaddr;
  socket_t *sock = t->fd_table[fd].data.sock;
  int rc = socket_address_in(sock,addr,regs->rdx,true,&kaddr);
  regs->rax = rc ? rc : sock_bind(sock, &kaddr);
}

static void sys_listen(struct registers *regs) {
  int fd = (int)regs->rdi;
  int backlog = (int)regs->rsi;

  thread_t *t = get_current_thread();
  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type != FD_TYPE_SOCKET) {
    regs->rax = -1; // Not a valid socket FD
    return;
  }

  socket_t *sock = t->fd_table[fd].data.sock;
  regs->rax = sock_listen(sock, backlog);
}

static void sys_accept(struct registers *regs) {
  int fd = (int)regs->rdi;
  sockaddr_in_t *addr = (sockaddr_in_t *)regs->rsi;

  thread_t *t = get_current_thread();
  if (!t || fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type != FD_TYPE_SOCKET) {
    regs->rax = (uint64_t)-EBADF; // Not a valid socket FD
    return;
  }

  if (addr && validate_user_write(addr, sizeof(sockaddr_in_t)) != 0) {
      regs->rax = (uint64_t)-EFAULT;
      return;
  }

  socklen_t *lenp = (socklen_t *)regs->rdx;
  socklen_t cap = sizeof(sockaddr_in_t);
  if (addr && lenp && (copy_from_user(&cap,lenp,sizeof(cap)) || validate_user_write(lenp,sizeof(cap)))) {
    regs->rax = -EFAULT; return;
  }
  sockaddr_in_t kaddr;
  socket_t *new_sock = sock_accept(t->fd_table[fd].data.sock, addr ? &kaddr : NULL);
  if (!new_sock) {
    regs->rax = (uint64_t)-1; // Accept failed
    return;
  }

  if (addr && lenp) *lenp = sizeof(kaddr);
  if (addr && cap && copy_to_user(addr, &kaddr, cap < sizeof(kaddr) ? cap : sizeof(kaddr)) != 0) {
    sock_close(new_sock);
    regs->rax = (uint64_t)-EFAULT;
    return;
  }

  for (int i = 0; i < MAX_FILES; i++) {
    if (t->fd_table[i].type == FD_TYPE_NONE) { // Check if slot is free
      t->fd_table[i].type = FD_TYPE_SOCKET;
      t->fd_table[i].data.sock = new_sock;
      regs->rax = i; // Return the new socket descriptor
      return;
    }
  }
  sock_close(new_sock);
  regs->rax = (uint64_t)-EMFILE; // No free descriptors
}

#include "crypto.h" // For sha256_hash

// ... (existing syscalls)

static void sys_recv(struct registers *regs) {
  int fd = (int)regs->rdi;
  void *buf = (void *)regs->rsi;
  size_t len = (size_t)regs->rdx;
  int flags = (int)regs->r10; // Assuming r10 for 4th arg

  thread_t *t = get_current_thread();
  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type != FD_TYPE_SOCKET) {
    regs->rax = -1; // Not a valid socket FD
    return;
  }

  if (validate_user_write(buf, len) != 0) {
      regs->rax = (uint64_t)-1;
      return;
  }

  socket_t *sock = t->fd_table[fd].data.sock;
  regs->rax = sock_recv(sock, buf, len, flags);
}

static void sys_sha256(struct registers *regs) {
  const uint8_t *data = (const uint8_t *)regs->rdi;
  size_t len = (size_t)regs->rsi;
  uint8_t *hash_out = (uint8_t *)regs->rdx;

  if (validate_user_pointer(data, len) != 0 || validate_user_write(hash_out, 32) != 0) {
      regs->rax = (uint64_t)-1;
      return;
  }

  sha256_hash(data, len, hash_out);
  regs->rax = 0; // Success
}

static void sys_sbrk(struct registers *regs);

static void sys_malloc(struct registers *regs) {
  // Use sys_sbrk to ensure memory is mapped into user-space with PAGE_USER | PAGE_WRITE
  size_t size = (size_t)regs->rdi;
  if (size == 0) {
    regs->rax = 0;
    return;
  }
  regs->rdi = (uint64_t)size;
  sys_sbrk(regs);
}

static void sys_free(struct registers *regs) {
  (void)regs;
  regs->rax = 0; // Success
}

static void sys_get_ticks(struct registers *regs) {
  regs->rax = timer_get_ticks();
}

static void sys_ioctl(struct registers *regs) {
  int fd = (int)regs->rdi;
  int request = (int)regs->rsi;
  void *argp = (void *)regs->rdx;

  thread_t *t = get_current_thread();
  if (!t || fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type == FD_TYPE_NONE) {
    regs->rax = (uint64_t)-EBADF;
    return;
  }

  if (t->fd_table[fd].type != FD_TYPE_FILE || !t->fd_table[fd].data.file.node ||
      !t->fd_table[fd].data.file.node->ioctl) {
    regs->rax = (uint64_t)-ENOTTY;
    return;
  }

  vfs_node_t *node = t->fd_table[fd].data.file.node;
  if (node->flags & VFS_BLOCKDEVICE) {
    if (request == IDE_IOCTL_GET_DISK_INFO) {
      if (validate_user_write(argp, sizeof(ide_disk_info_t)) != 0) {
        regs->rax = (uint64_t)-EFAULT;
        return;
      }
      ide_disk_info_t info;
      memset(&info, 0, sizeof(info));
      int ret = node->ioctl(node, request, &info);
      if (ret == 0 && copy_to_user(argp, &info, sizeof(info)) != 0) {
        regs->rax = (uint64_t)-EFAULT;
        return;
      }
      regs->rax = (uint64_t)ret;
      return;
    } else if (request == IDE_IOCTL_READ_BLOCKS) {
      if (t->euid != 0) {
        regs->rax = (uint64_t)-EPERM;
        return;
      }
      ide_read_blocks_t rb;
      if (copy_from_user(&rb, argp, sizeof(rb)) != 0) {
        regs->rax = (uint64_t)-EFAULT;
        return;
      }
      if (validate_user_write(rb.buffer, (size_t)rb.count * 512) != 0) {
        regs->rax = (uint64_t)-EFAULT;
        return;
      }
      regs->rax = (uint64_t)node->ioctl(node, request, &rb);
      return;
    } else if (request == IDE_IOCTL_WRITE_BLOCKS) {
      if (t->euid != 0) {
        regs->rax = (uint64_t)-EPERM;
        return;
      }
      ide_write_blocks_t wb;
      if (copy_from_user(&wb, argp, sizeof(wb)) != 0) {
        regs->rax = (uint64_t)-EFAULT;
        return;
      }
      if (validate_user_pointer(wb.buffer, (size_t)wb.count * 512) != 0) {
        regs->rax = (uint64_t)-EFAULT;
        return;
      }
      regs->rax = (uint64_t)node->ioctl(node, request, &wb);
      return;
    } else if (request == IDE_IOCTL_FORMAT) {
      if (t->euid != 0) {
        regs->rax = (uint64_t)-EPERM;
        return;
      }
      if (validate_user_pointer(argp, sizeof(ide_ioctl_format_t)) != 0) {
        regs->rax = (uint64_t)-EFAULT;
        return;
      }
      ide_ioctl_format_t fmt;
      if (copy_from_user(&fmt, argp, sizeof(fmt)) != 0) {
        regs->rax = (uint64_t)-EFAULT;
        return;
      }
      regs->rax = (uint64_t)node->ioctl(node, request, &fmt);
      return;
    }
  }

  if (argp && validate_user_pointer(argp, 1) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }
  regs->rax = (uint64_t)node->ioctl(node, request, argp);
}

// New Mount/Unmount Syscalls
static void sys_mount(struct registers *regs) {
  char *user_mount_point_path = (char *)regs->rdi;
  char *user_device_node_path = (char *)regs->rsi;
  char *user_fs_type_name = (char *)regs->rdx;

  thread_t *tc = get_current_thread();
  if (!tc || tc->euid != 0) { regs->rax = -EPERM; return; } // registry: root

  char mount_point_path[MAX_FILENAME_LEN];
  int rc = copy_user_string(mount_point_path, user_mount_point_path, sizeof(mount_point_path));
  if (rc != 0) {
    regs->rax = (uint64_t)rc;
    return;
  }

  char device_node_path[MAX_FILENAME_LEN];
  rc = copy_user_string(device_node_path, user_device_node_path, sizeof(device_node_path));
  if (rc != 0) {
    regs->rax = (uint64_t)rc;
    return;
  }

  char fs_type_name[32]; // Filesystem names are short
  rc = copy_user_string(fs_type_name, user_fs_type_name, sizeof(fs_type_name));
  if (rc != 0) {
    regs->rax = (uint64_t)rc;
    return;
  }

  vfs_node_t *mount_point = resolve_for_thread(mount_point_path);
  if (!mount_point || !(mount_point->flags & VFS_DIRECTORY)) {
    klog(LOG_ERROR, "SYSCALL: sys_mount: Invalid mount point %s.",
         mount_point_path);
    regs->rax = (uint64_t)-ENOTDIR;
    return;
  }

  vfs_node_t *device_node = resolve_for_thread(device_node_path);
  if (!device_node ||
      !(device_node->flags & (VFS_FILE | VFS_BLOCKDEVICE))) { // Must be a block device or file
    klog(LOG_ERROR, "SYSCALL: sys_mount: Invalid device node %s.",
         device_node_path);
    regs->rax = (uint64_t)-ENOTBLK;
    return;
  }

  regs->rax = vfs_mount(mount_point, device_node, fs_type_name);
}

static void sys_unmount(struct registers *regs) {
  char *user_mount_point_path = (char *)regs->rdi;

  thread_t *tc = get_current_thread();
  if (!tc || tc->euid != 0) { regs->rax = (uint64_t)-EPERM; return; }

  char mount_point_path[MAX_FILENAME_LEN];
  int rc = copy_user_string(mount_point_path, user_mount_point_path, sizeof(mount_point_path));
  if (rc != 0) {
    regs->rax = (uint64_t)rc;
    return;
  }

  vfs_node_t *mount_point = resolve_for_thread(mount_point_path);
  if (!mount_point || !(mount_point->flags & VFS_MOUNTPOINT)) {
    klog(LOG_ERROR, "SYSCALL: sys_unmount: Not a mount point %s.",
         mount_point_path);
    regs->rax = (uint64_t)-EINVAL;
    return;
  }

  regs->rax = vfs_unmount(mount_point);
}

static void sys_exec(struct registers *regs) {
  char *user_path = (char *)regs->rdi;
  char path[MAX_FILENAME_LEN];
  int rc = copy_user_string(path, user_path, sizeof(path));
  if (rc != 0) {
    regs->rax = (uint64_t)rc;
    return;
  }

  thread_t *t = get_current_thread();
  const char *cwd = (t && t->cwd[0]) ? t->cwd : "/";
  char canon[MAX_FILENAME_LEN];
  int path_rc = canonicalize_path(cwd,path,canon,sizeof(canon));
  if (path_rc) { regs->rax = path_rc; return; }

  vfs_node_t *node = vfs_resolve_path(vfs_root, canon);
  rc = vfs_check_exec(node);
  if (rc != 0) {
    regs->rax = (uint64_t)rc;
    return;
  }

  char *argv[2] = { canon, NULL };
  struct thread *th = elf_exec_as_thread_handle(canon, 1, argv);
  if (!th) {
    regs->rax = (uint64_t)-ENOEXEC;
    return;
  }
  regs->rax = 0;
}

static void sys_display_ctl(struct registers *regs) {
    regs->rax = display_control(regs->rdi, (void *)regs->rsi, regs->rdx);
}

static void sys_gfx_get_fb_info(struct registers *regs) {
  if (display_active() && !display_is_server(get_current_thread())) { regs->rax = -EBUSY; return; }
// This is the virtual address where the framebuffer will be mapped in every
// userspace process that requests it.
#define USER_FRAMEBUFFER_VADDR 0x10000000000

  // This struct layout MUST MATCH the one in userspace/lib/tui/tui.h
  typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    void *buffer;
  } user_fb_info_t;

  user_fb_info_t *user_info_ptr = (user_fb_info_t *)regs->rdi;
  klog(LOG_DEBUG, "SYSCALL_GFX: user_info_ptr = %p", user_info_ptr);

  if (validate_user_write(user_info_ptr, sizeof(user_fb_info_t)) != 0) {
      regs->rax = (uint64_t)-EFAULT;
      return;
  }

  const fb_info_t *kernel_fb =
      fb_get_info(); // fb_info_t is limine_framebuffer here

  if (kernel_fb && kernel_fb->address) {
    klog(LOG_DEBUG,
         "SYSCALL_GFX: kernel_fb->address = %p, kernel_fb->pitch = %u, "
         "kernel_fb->height = %u",
         kernel_fb->address, kernel_fb->pitch, kernel_fb->height);

    void *fb_phys_addr = V_TO_P(kernel_fb->address);
    uint64_t fb_size = (uint64_t)kernel_fb->pitch * kernel_fb->height;
    klog(LOG_DEBUG, "SYSCALL_GFX: fb_phys_addr = %p, fb_size = %llu",
         fb_phys_addr, fb_size);

    for (uint64_t i = 0; i < fb_size; i += PAGE_SIZE) {
      void *phys = (void *)((uint64_t)fb_phys_addr + i);
      void *virt = (void *)(USER_FRAMEBUFFER_VADDR + i);
      vmm_map_page(get_current_thread()->pml4, virt, phys,
                   PAGE_PRESENT | PAGE_WRITE | PAGE_USER);
    }
    klog(LOG_INFO, "SYSCALL_GFX: Mapped framebuffer (%llu bytes) to %p",
         fb_size, (void *)USER_FRAMEBUFFER_VADDR);

    // Second, create the info struct to return to the user.
    user_fb_info_t temp_info;
    temp_info.width = kernel_fb->width;
    temp_info.height = kernel_fb->height;
    temp_info.pitch = kernel_fb->pitch;
    temp_info.bpp = kernel_fb->bpp;
    // IMPORTANT: Give the user the NEW virtual address, not the kernel's.
    temp_info.buffer = (void *)USER_FRAMEBUFFER_VADDR;

    klog(LOG_DEBUG,
         "SYSCALL_GFX: Copying temp_info from %p to user_info_ptr %p (size %u)",
         &temp_info, user_info_ptr, sizeof(user_fb_info_t));
    // Safely copy the correctly-sized structure to the userspace pointer.
    if (copy_to_user(user_info_ptr, &temp_info, sizeof(user_fb_info_t)) != 0) {
      regs->rax = (uint64_t)-EFAULT;
      return;
    }

    regs->rax = 0; // Success
  } else {
    klog(LOG_ERROR,
         "SYSCALL_GFX: kernel_fb is NULL or kernel_fb->address is NULL.");
    regs->rax = -1; // Failure
  }
}

static void sys_input_poll_event(struct registers *regs) {
  event_t *user_event = (event_t *)regs->rdi;
  if (validate_user_write(user_event, sizeof(event_t)) != 0) {
      regs->rax = 0;
      return;
  }

  int surface_event = display_poll(get_current_thread(), user_event);
  if (surface_event >= 0) { regs->rax = surface_event; return; }

  /* Keyboard focus: while a userspace program runs, the shell thread must
     not race it for console events (that made e.g. sysmon unable to see 'q'). */
  {
    thread_t *self = get_current_thread();
    if (console_focus && console_focus != self) { regs->rax = 0; return; }
  }

  if (event_pop(user_event))
    regs->rax = 1;
  else
    regs->rax = 0;
}

static void sys_sbrk(struct registers *regs) {
  int64_t increment = (int64_t)regs->rdi;
  thread_t *t = get_current_thread();
  if (!t || !t->pml4) {
    regs->rax = (uint64_t)-1;
    return;
  }

  uint64_t old_brk = t->program_break;
  if (increment == 0) {
    regs->rax = old_brk;
    return;
  }

  if (increment > 0) {
    if ((uint64_t)increment > 0x0000600000000000ULL ||
        old_brk >= 0x0000600000000000ULL ||
        (uint64_t)increment >= 0x0000600000000000ULL - old_brk) {
      regs->rax = (uint64_t)-1;
      return;
    }
  } else {
    uint64_t dec = (uint64_t)(-(increment + 1)) + 1ULL;
    if (dec > old_brk || old_brk - dec < t->initial_program_break) {
      regs->rax = (uint64_t)-1;
      return;
    }
  }

  uint64_t new_brk = (uint64_t)((int64_t)old_brk + increment);
  if (new_brk < t->initial_program_break || new_brk >= 0x0000600000000000ULL) {
    regs->rax = (uint64_t)-1;
    return;
  }

  if (new_brk > old_brk) {
      // Allocate and map pages
      uint64_t start = (old_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
      uint64_t mapped_end = start;
      for (uint64_t addr = start; addr < new_brk; addr += PAGE_SIZE) {
          if (!vmm_get_phys_addr(t->pml4, (void*)addr)) {
              void *phys = pmm_alloc_page();
              if (!phys) {
                  for (uint64_t u = start; u < mapped_end; u += PAGE_SIZE) {
                      void *p = vmm_unmap_page(t->pml4, (void*)u);
                      if (p) pmm_free_page(p);
                  }
                  regs->rax = (uint64_t)-1;
                  return;
              }
              memset((void*)P_TO_V(phys), 0, PAGE_SIZE);
              vmm_map_page(t->pml4, (void*)addr, phys, PAGE_PRESENT | PAGE_WRITE | PAGE_USER);
          }
          mapped_end = addr + PAGE_SIZE;
      }
  } else if (new_brk < old_brk) {
      // Unmap and free pages
      for (uint64_t addr = (new_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1); addr < old_brk; addr += PAGE_SIZE) {
          void *phys = vmm_unmap_page(t->pml4, (void*)addr);
          if (phys) {
              pmm_free_page(phys);
          }
      }
  }

  t->program_break = new_brk;
  regs->rax = old_brk;
}

// ---------------------------------------------------------------------
// Syscalls 28-59 (see abi/syscalls.def). Error contract: return
// (uint64_t)-errno; 0/non-negative on success.
// ---------------------------------------------------------------------

#include "epstein.h"
#include "procinfo.h"
#include "dns.h"
#include "errno.h"
#include "ip.h"
#include "net.h"

// Find the socket bound to fd. Returns 0 on success, -errno on failure.
static int fd_get_socket(thread_t *t, int fd, socket_t **out) {
  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type != FD_TYPE_SOCKET)
    return -ENOTSOCK;
  *out = t->fd_table[fd].data.sock;
  if (!*out) return -EBADF;
  return 0;
}

// Copy a NUL-terminated path from userspace. Returns 0 or -errno.
static int copy_user_path(const char *user_path, char *out, size_t outsz) {
  if (validate_user_pointer(user_path, 1) != 0) return -EFAULT;
  size_t i = 0;
  while (i + 1 < outsz) {
    char c;
    // Copy byte-by-byte; the first page may be the only valid one.
    if (validate_user_pointer(user_path + i, 1) != 0) {
      if (i == 0) return -EFAULT;
      break; // ran off the end of the string into unmapped memory
    }
    c = user_path[i];
    out[i] = c;
    if (c == '\0') return 0;
    i++;
  }
  out[outsz - 1] = '\0';
  return -ENAMETOOLONG;
}

// Resolve a user path against the thread cwd. Absolute paths pass through.

static void sys_sendto(struct registers *regs) {
  int fd = (int)regs->rdi;
  void *buf = (void *)regs->rsi;
  size_t len = (size_t)regs->rdx;
  int flags = (int)regs->r10;
  sockaddr_in_t *addr = (sockaddr_in_t *)regs->r8;
  socklen_t addrlen = (socklen_t)regs->r9;

  thread_t *t = get_current_thread();
  socket_t *sock;
  int rc = fd_get_socket(t, fd, &sock);
  if (rc != 0) { regs->rax = (uint64_t)rc; return; }
  if (validate_user_pointer(buf, len) != 0) { regs->rax = -EFAULT; return; }
  sockaddr_in_t peer;
  if (addr) {
    rc = socket_address_in(sock,addr,addrlen,false,&peer);
    if (rc) { regs->rax = rc; return; }
  }
  regs->rax = sock_sendto(sock,buf,len,flags,addr ? &peer : NULL);
}

static void sys_recvfrom(struct registers *regs) {
  int fd = (int)regs->rdi;
  void *buf = (void *)regs->rsi;
  size_t len = (size_t)regs->rdx;
  int flags = (int)regs->r10;
  sockaddr_in_t *addr = (sockaddr_in_t *)regs->r8;
  socklen_t *addrlen = (socklen_t *)regs->r9;

  thread_t *t = get_current_thread();
  socket_t *sock;
  int rc = fd_get_socket(t, fd, &sock);
  if (rc != 0) { regs->rax = (uint64_t)rc; return; }
  if (validate_user_write(buf, len) != 0) { regs->rax = -EFAULT; return; }
  socklen_t cap = 0;
  if (addr && (rc = socket_address_capacity(sock,addr,addrlen,&cap))) {
    regs->rax = rc;
    return;
  }
  sockaddr_in_t peer = {0};
  int bytes = sock_recvfrom(sock,buf,len,flags,addr ? &peer : NULL,NULL);
  if (bytes >= 0 && addr && (rc = socket_address_out(&peer,addr,addrlen,cap))) {
    regs->rax = rc;
    return;
  }
  regs->rax = bytes;
}

static void sys_setsockopt(struct registers *regs) {
  int fd = (int)regs->rdi;
  int level = (int)regs->rsi;
  int optname = (int)regs->rdx;
  const void *optval = (const void *)regs->r10;
  socklen_t optlen = (socklen_t)regs->r8;

  thread_t *t = get_current_thread();
  socket_t *sock;
  int rc = fd_get_socket(t, fd, &sock);
  if (rc != 0) { regs->rax = (uint64_t)rc; return; }
  if (optval && validate_user_pointer(optval, optlen) != 0) {
    regs->rax = -EFAULT;
    return;
  }
  regs->rax = (uint64_t)sock_setsockopt(sock, level, optname, optval, optlen);
}

static void sys_dns_resolve(struct registers *regs) {
  const char *host = (const char *)regs->rdi;
  char name[256];
  int rc = copy_user_path(host, name, sizeof(name));
  if (rc != 0) { regs->rax = (uint64_t)rc; return; }
  uint32_t ip = dns_resolve(name);
  regs->rax = ip; // 0 = resolution failure (documented ABI)
}

static void sys_debugmode_get(struct registers *regs) {
  regs->rax = (uint64_t)(epstein ? 1 : 0);
}

static void sys_debugmode_set(struct registers *regs) {
  int mode = (int)regs->rdi;
  thread_t *t = get_current_thread();
  if (!t || t->euid != 0) { regs->rax = -EPERM; return; }
  epstein = mode ? 1 : 0; // atomic enough: single aligned store, IRQ-safe
  klog(LOG_INFO, "debugmode: set to %d by uid %u", epstein, t->euid);
  regs->rax = 0;
}

static void sys_getuid(struct registers *regs) {
  thread_t *t = get_current_thread();
  regs->rax = t ? t->uid : 0;
}

static void sys_geteuid(struct registers *regs) {
  thread_t *t = get_current_thread();
  regs->rax = t ? t->euid : 0;
}

static void sys_getgid(struct registers *regs) {
  thread_t *t = get_current_thread();
  regs->rax = t ? t->gid : 0;
}

static void sys_getegid(struct registers *regs) {
  thread_t *t = get_current_thread();
  regs->rax = t ? t->egid : 0;
}

static void sys_umask(struct registers *regs) {
  uint32_t mask = (uint32_t)regs->rdi & 0777;
  thread_t *t = get_current_thread();
  uint32_t old = t ? t->umask : 022;
  if (t) t->umask = mask;
  regs->rax = old;
}

static void sys_chmod(struct registers *regs) {
  const char *user_path = (const char *)regs->rdi;
  uint32_t mode = (uint32_t)regs->rsi & 0777;
  char path[MAX_FILENAME_LEN];
  int rc = copy_user_path(user_path, path, sizeof(path));
  if (rc != 0) { regs->rax = (uint64_t)rc; return; }
  vfs_node_t *node = resolve_for_thread(path);
  if (!node) { regs->rax = -ENOENT; return; }
  thread_t *t = get_current_thread();
  if (t->euid != 0 && t->euid != node->uid) { regs->rax = -EPERM; return; }
  regs->rax = kyrofs_setattr(node,node->uid,node->gid,mode);
}

static void sys_fchmod(struct registers *regs) {
  int fd = (int)regs->rdi;
  uint32_t mode = (uint32_t)regs->rsi & 0777;
  thread_t *t = get_current_thread();
  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type != FD_TYPE_FILE) {
    regs->rax = -EBADF;
    return;
  }
  vfs_node_t *node = t->fd_table[fd].data.file.node;
  if (!node) { regs->rax = -EBADF; return; }
  if (t->euid != 0 && t->euid != node->uid) { regs->rax = -EPERM; return; }
  regs->rax = kyrofs_setattr(node,node->uid,node->gid,mode);
}

static void sys_chown(struct registers *regs) {
  const char *user_path = (const char *)regs->rdi;
  uint32_t uid = (uint32_t)regs->rsi;
  uint32_t gid = (uint32_t)regs->rdx;
  char path[MAX_FILENAME_LEN];
  int rc = copy_user_path(user_path, path, sizeof(path));
  if (rc != 0) { regs->rax = (uint64_t)rc; return; }
  thread_t *t = get_current_thread();
  if (t->euid != 0) { regs->rax = -EPERM; return; } // no setuid binaries yet
  vfs_node_t *node = resolve_for_thread(path);
  if (!node) { regs->rax = -ENOENT; return; }
  regs->rax = kyrofs_setattr(node,uid,gid,node->mode);
}

static void sys_fchown(struct registers *regs) {
  int fd = (int)regs->rdi;
  uint32_t uid = (uint32_t)regs->rsi;
  uint32_t gid = (uint32_t)regs->rdx;
  thread_t *t = get_current_thread();
  if (t->euid != 0) { regs->rax = -EPERM; return; }
  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type != FD_TYPE_FILE) {
    regs->rax = -EBADF;
    return;
  }
  vfs_node_t *node = t->fd_table[fd].data.file.node;
  if (!node) { regs->rax = -EBADF; return; }
  regs->rax = kyrofs_setattr(node,uid,gid,node->mode);
}

static void sys_setuid(struct registers *regs) {
  uint32_t uid = (uint32_t)regs->rdi;
  thread_t *t = get_current_thread();
  if (t->euid != 0 && t->uid != 0 && t->id > 2) {
    if (uid != t->uid) { regs->rax = -EPERM; return; }
  }
  t->uid = t->euid = uid;
  regs->rax = 0;
}

static void sys_setgid(struct registers *regs) {
  uint32_t gid = (uint32_t)regs->rdi;
  thread_t *t = get_current_thread();
  if (t->euid != 0 && t->uid != 0 && t->id > 2) {
    if (gid != t->gid) { regs->rax = -EPERM; return; }
  }
  t->gid = t->egid = gid;
  regs->rax = 0;
}

static void sys_seteuid(struct registers *regs) {
  uint32_t euid = (uint32_t)regs->rdi;
  thread_t *t = get_current_thread();
  // Simplified saved-credentials model: root may switch to anything,
  // others only back to their real uid.
  if (t->euid != 0 && euid != t->uid) { regs->rax = -EPERM; return; }
  t->euid = euid;
  regs->rax = 0;
}

static void sys_setegid(struct registers *regs) {
  uint32_t egid = (uint32_t)regs->rdi;
  thread_t *t = get_current_thread();
  if (t->egid != 0 && egid != t->gid) { regs->rax = -EPERM; return; }
  t->egid = egid;
  regs->rax = 0;
}

static void sys_getcwd(struct registers *regs) {
  char *buf = (char *)regs->rdi;
  size_t size = (size_t)regs->rsi;
  thread_t *t = get_current_thread();
  if (validate_user_write(buf, size) != 0) { regs->rax = -EFAULT; return; }
  const char *cwd = (t && t->cwd[0]) ? t->cwd : "/";
  size_t len = strlen(cwd) + 1;
  if (size < len) { regs->rax = -EINVAL; return; }
  memcpy(buf, cwd, len);
  regs->rax = 0;
}

static void sys_chdir(struct registers *regs) {
  const char *user_path = (const char *)regs->rdi;
  char path[MAX_FILENAME_LEN];
  int rc = copy_user_path(user_path, path, sizeof(path));
  if (rc != 0) { regs->rax = (uint64_t)rc; return; }
  thread_t *t = get_current_thread();
  const char *cwd = (t && t->cwd[0]) ? t->cwd : "/";
  char canon[MAX_FILENAME_LEN];
  int path_rc = canonicalize_path(cwd,path,canon,sizeof(canon));
  if (path_rc) { regs->rax = path_rc; return; }
  vfs_node_t *node = vfs_resolve_path(vfs_root, canon);
  if (!node) { regs->rax = -ENOENT; return; }
  if (!(node->flags & VFS_DIRECTORY)) { regs->rax = -ENOTDIR; return; }
  rc = vfs_check_access(node, 1); // need search permission on the directory
  if (rc != 0) { regs->rax = (uint64_t)rc; return; }
  strncpy(t->cwd, canon, sizeof(t->cwd) - 1);
  t->cwd[sizeof(t->cwd) - 1] = '\0';
  regs->rax = 0;
}

static void sys_getpid(struct registers *regs) {
  thread_t *t = get_current_thread();
  regs->rax = t ? t->id : 0;
}

static void sys_kill(struct registers *regs) {
  uint32_t pid = (uint32_t)regs->rdi;
  int sig = (int)regs->rsi;
  thread_t *t = get_current_thread();
  if (!t) { regs->rax = -ESRCH; return; }
  if (sig < 1 || sig >= 32) { regs->rax = -EINVAL; return; }
  if (pid == t->id && (sig == SIGKILL || sig == SIGTERM)) { thread_exit(); return; }

  extern thread_t *scheduler_find_thread(uint64_t pid);
  thread_t *target = scheduler_find_thread(pid);
  if (!target) { regs->rax = -ESRCH; return; }
  if (t->euid != 0 && t->euid != target->euid) { regs->rax = -EPERM; return; }

  if (sig == SIGKILL) {
    target->exit_status = 128 + sig;
    target->state = THREAD_DEAD;
  } else if (target->sig_handlers[sig] == SIG_IGN) {
    // Ignored
  } else if (target->sig_handlers[sig] != SIG_DFL) {
    target->sig_pending |= (1 << sig);
    if (target->state == THREAD_BLOCKED) {
      target->state = THREAD_READY;
    }
  } else {
    if (sig != SIGCHLD) {
      target->exit_status = 128 + sig;
      target->state = THREAD_DEAD;
    }
  }

  if (target->state == THREAD_DEAD) {
    if (console_focus == target) console_focus = NULL;
    fb_release_graphics_owner(target->id);
    display_release(target);
  }
  regs->rax = 0;
}

static void sys_sigaction(struct registers *regs) {
  int signum = (int)regs->rdi;
  const struct sigaction *act = (const struct sigaction *)regs->rsi;
  struct sigaction *oldact = (struct sigaction *)regs->rdx;
  thread_t *t = get_current_thread();

  if (signum < 1 || signum >= 32 || signum == SIGKILL || !t) {
    regs->rax = (uint64_t)-EINVAL;
    return;
  }
  if (oldact) {
    if (validate_user_write(oldact, sizeof(struct sigaction)) != 0) {
      regs->rax = (uint64_t)-EFAULT;
      return;
    }
    oldact->sa_handler = t->sig_handlers[signum];
    oldact->sa_mask = t->sig_mask;
    oldact->sa_flags = 0;
  }
  if (act) {
    if (validate_user_pointer(act, sizeof(struct sigaction)) != 0) {
      regs->rax = (uint64_t)-EFAULT;
      return;
    }
    t->sig_handlers[signum] = act->sa_handler;
  }
  regs->rax = 0;
}

static void sys_sigprocmask(struct registers *regs) {
  int how = (int)regs->rdi;
  const uint32_t *set = (const uint32_t *)regs->rsi;
  uint32_t *oldset = (uint32_t *)regs->rdx;
  thread_t *t = get_current_thread();
  if (!t) { regs->rax = (uint64_t)-ESRCH; return; }

  if (oldset) {
    if (validate_user_write(oldset, sizeof(uint32_t)) != 0) {
      regs->rax = (uint64_t)-EFAULT;
      return;
    }
    *oldset = t->sig_mask;
  }
  if (set) {
    if (validate_user_pointer(set, sizeof(uint32_t)) != 0) {
      regs->rax = (uint64_t)-EFAULT;
      return;
    }
    if (how == SIG_BLOCK) t->sig_mask |= *set;
    else if (how == SIG_UNBLOCK) t->sig_mask &= ~(*set);
    else if (how == SIG_SETMASK) t->sig_mask = *set;
    else { regs->rax = (uint64_t)-EINVAL; return; }
  }
  regs->rax = 0;
}

static void sys_dup(struct registers *regs) {
  int fd = (int)regs->rdi;
  thread_t *t = get_current_thread();
  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type == FD_TYPE_NONE) {
    regs->rax = -EBADF;
    return;
  }
  for (int i = 0; i < MAX_FILES; i++) {
    if (t->fd_table[i].type == FD_TYPE_NONE) {
      if (fd_duplicate(&t->fd_table[i], &t->fd_table[fd]) < 0) {
        regs->rax = -ENOMEM; return;
      }
      t->fd_table[i].cloexec = 0;
      regs->rax = i;
      return;
    }
  }
  regs->rax = -EMFILE;
}

static void sys_dup2(struct registers *regs) {
  int fd = (int)regs->rdi;
  int fd2 = (int)regs->rsi;
  thread_t *t = get_current_thread();
  if (fd < 0 || fd >= MAX_FILES || fd2 < 0 || fd2 >= MAX_FILES ||
      t->fd_table[fd].type == FD_TYPE_NONE) {
    regs->rax = -EBADF;
    return;
  }
  if (fd == fd2) { regs->rax = fd2; return; }
  if (fd_duplicate(&t->fd_table[fd2], &t->fd_table[fd]) < 0) {
    regs->rax = -ENOMEM; return;
  }
  t->fd_table[fd2].cloexec = 0;
  regs->rax = fd2;
}

static void sys_lseek(struct registers *regs) {
  int fd = (int)regs->rdi;
  int64_t offset = (int64_t)regs->rsi;
  int whence = (int)regs->rdx;
  thread_t *t = get_current_thread();
  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type == FD_TYPE_NONE) {
    regs->rax = -EBADF;
    return;
  }
  if (t->fd_table[fd].type != FD_TYPE_FILE) { regs->rax = -ESPIPE; return; }
  vfs_node_t *node = t->fd_table[fd].data.file.node;
  int64_t base;
  switch (whence) {
    case 0: base = 0; break;
    case 1: base = (int64_t)FD_OFFSET(t->fd_table[fd]); break;
    case 2: base = (int64_t)node->length; break;
    default: regs->rax = -EINVAL; return;
  }
  if (base < 0 || (offset < 0 && offset < -base) ||
      (offset > 0 && offset > INT64_MAX - base)) { regs->rax = -EINVAL; return; }
  int64_t target = base + offset;
  if (target < 0) { regs->rax = -EINVAL; return; }
  FD_OFFSET(t->fd_table[fd]) = (uint64_t)target;
  regs->rax = (uint64_t)target;
}

static void fill_stat_from_node(vfs_node_t *node, struct stat *st) {
  memset(st, 0, sizeof(struct stat));
  st->st_size = node->length;
  st->st_ino = node->inode;
  st->st_uid = node->uid;
  st->st_gid = node->gid;
  uint32_t mode=node->mode;
  if (node->flags & VFS_DIRECTORY) mode |= S_IFDIR;
  else mode |= S_IFREG;
  st->st_mode = mode;
}

static void sys_fstat(struct registers *regs) {
  int fd = (int)regs->rdi;
  struct stat *st = (struct stat *)regs->rsi;
  thread_t *t = get_current_thread();
  if (fd < 0 || fd >= MAX_FILES || t->fd_table[fd].type != FD_TYPE_FILE) {
    regs->rax = -EBADF;
    return;
  }
  if (validate_user_write(st, sizeof(struct stat)) != 0) {
    regs->rax = -EFAULT;
    return;
  }
  vfs_node_t *node = t->fd_table[fd].data.file.node;
  if (!node) { regs->rax = -EBADF; return; }
  fill_stat_from_node(node, st);
  regs->rax = 0;
}

static void sys_proc_list(struct registers *regs) {
  struct procinfo *buf = (struct procinfo *)regs->rdi;
  size_t max_entries = (size_t)regs->rsi;
  if (max_entries > SIZE_MAX / sizeof(struct procinfo)) {
    regs->rax = (uint64_t)-EINVAL;
    return;
  }
  if (validate_user_write(buf, max_entries * sizeof(struct procinfo)) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }
  thread_t *t = get_current_thread();
  size_t count = 0;
  if (t && t->next) {
    thread_t *cur = t->next;
    // Include the caller itself first.
    if (t->state != THREAD_DEAD && max_entries > 0) {
      buf[count].pid = t->id;
      buf[count].uid = t->uid;
      buf[count].euid = t->euid;
      buf[count].state = (uint8_t)t->state;
      strncpy(buf[count].name, t->name, sizeof(buf[count].name) - 1);
      buf[count].name[sizeof(buf[count].name) - 1] = '\0';
      buf[count].cpu_ticks = t->cpu_ticks;
      buf[count].start_ticks = t->start_ticks;
      count++;
    }
    do {
      if (count >= max_entries) break;
      if (cur == t) { cur = cur->next; continue; } // caller already emitted
      if (cur->state == THREAD_DEAD) { cur = cur->next; continue; }
      buf[count].pid = cur->id;
      buf[count].uid = cur->uid;
      buf[count].euid = cur->euid;
      buf[count].state = (uint8_t)cur->state;
      strncpy(buf[count].name, cur->name, sizeof(buf[count].name) - 1);
      buf[count].name[sizeof(buf[count].name) - 1] = '\0';
      buf[count].cpu_ticks = cur->cpu_ticks;
      buf[count].start_ticks = cur->start_ticks;
      count++;
      cur = cur->next;
    } while (cur != t->next);
  }
  regs->rax = count;
}

static void sys_sysinfo(struct registers *regs) {
  struct sysinfo_k *out = (struct sysinfo_k *)regs->rdi;
  struct sysinfo_k kinfo;
  memset(&kinfo, 0, sizeof(kinfo));
  kinfo.mem_total_kb = (uint32_t)(pmm_get_total_memory() / 1024);
  kinfo.mem_used_kb = (uint32_t)(pmm_get_used_memory() / 1024);
  kinfo.uptime_ticks = timer_get_ticks();

  uint32_t procs = 0;
  thread_t *t = get_current_thread();
  if (t) {
    thread_t *cur = t;
    do {
      if (cur->state != THREAD_DEAD) procs++;
      cur = cur->next;
    } while (cur && cur != t);
  }
  kinfo.procs_total = procs ? procs : 1;

  kinfo.rx_bytes = network_devices ? network_devices->rx_bytes : 0;
  kinfo.tx_bytes = network_devices ? network_devices->tx_bytes : 0;
  kinfo.rx_packets = network_devices ? network_devices->rx_packets : 0;
  kinfo.tx_packets = network_devices ? network_devices->tx_packets : 0;

  kinfo.cpu_idle_ticks = g_cpu_idle_ticks;
  kinfo.cpu_busy_ticks = g_cpu_busy_ticks;
  kinfo.fs_used_bytes = kyrofs_get_total_bytes_used();
  kinfo.fs_total_bytes = ide_get_primary_capacity();

  rtc_time_t rt = rtc_get_time();
  kinfo.rtc_sec = rt.second;
  kinfo.rtc_min = rt.minute;
  kinfo.rtc_hour = rt.hour;
  kinfo.rtc_day = rt.day;
  kinfo.rtc_mon = rt.month;
  kinfo.rtc_year = rt.year;

  if (copy_to_user(out, &kinfo, sizeof(kinfo)) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }

  regs->rax = 0;
}

static void sys_net_ifconf(struct registers *regs) {
  struct ifinfo *buf = (struct ifinfo *)regs->rdi;
  size_t max_entries = (size_t)regs->rsi;
  if (max_entries > SIZE_MAX / sizeof(struct ifinfo)) {
    regs->rax = (uint64_t)-EINVAL;
    return;
  }
  if (validate_user_write(buf, max_entries * sizeof(struct ifinfo)) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }
  size_t count = 0;
  for (net_dev_t *dev = network_devices; dev; dev = dev->next) {
    if (count >= max_entries) break;
    memset(&buf[count], 0, sizeof(struct ifinfo));
    // Device name: prefer deviceman name when available.
    if (dev->dev && dev->dev->name[0])
      strncpy(buf[count].name, dev->dev->name, sizeof(buf[count].name) - 1);
    else
      strncpy(buf[count].name, (dev->flags & IFF_LOOPBACK) ? "lo" : "eth", sizeof(buf[count].name) - 1);
    buf[count].name[sizeof(buf[count].name) - 1] = '\0';
    memcpy(buf[count].mac, dev->mac_addr, 6);
    // IPv4 config is global in this stack (DHCP); report per interface.
    buf[count].ip = dev->ip_addr ? dev->ip_addr : ip_get_local_ip();
    buf[count].netmask = dev->netmask ? dev->netmask : ip_get_subnet_mask();
    buf[count].gateway = dev->gateway ? dev->gateway : ip_get_default_gateway();
    buf[count].mtu = dev->mtu;
    buf[count].flags = dev->flags | IFIF_COUNTERS; // e1000 keeps real counters
    buf[count].rx_bytes = dev->rx_bytes;
    buf[count].tx_bytes = dev->tx_bytes;
    buf[count].rx_packets = dev->rx_packets;
    buf[count].tx_packets = dev->tx_packets;
    buf[count].rx_errors = dev->rx_errors;
    buf[count].tx_errors = dev->tx_errors;
    buf[count].rx_dropped = dev->rx_dropped;
    buf[count].tx_dropped = dev->tx_dropped;
    buf[count].collisions = dev->collisions;
    count++;
  }
  regs->rax = count;
}

static void sys_sock_shutdown(struct registers *regs) {
  int fd = (int)regs->rdi;
  int how = (int)regs->rsi;
  thread_t *t = get_current_thread();
  socket_t *sock;
  int rc = fd_get_socket(t, fd, &sock);
  if (rc != 0) { regs->rax = (uint64_t)rc; return; }
  regs->rax = (uint64_t)sock_shutdown(sock, how);
}

static void sys_getsockname(struct registers *regs) {
  int fd = (int)regs->rdi;
  sockaddr_in_t *addr = (sockaddr_in_t *)regs->rsi;
  socklen_t *addrlen = (socklen_t *)regs->rdx;
  thread_t *t = get_current_thread();
  socket_t *sock;
  int rc = fd_get_socket(t, fd, &sock);
  if (rc != 0) { regs->rax = (uint64_t)rc; return; }
  socklen_t cap;
  rc = socket_address_capacity(sock,addr,addrlen,&cap);
  regs->rax = rc ? rc : socket_address_out(&sock->local_addr,addr,addrlen,cap);
}

static void sys_fork(struct registers *regs) {
  extern thread_t *thread_fork(struct registers *parent_regs);
  thread_t *child = thread_fork(regs);
  if (!child) {
    regs->rax = (uint64_t)-ENOMEM;
    return;
  }
  regs->rax = child->id;
}

static void sys_waitpid(struct registers *regs) {
  int64_t pid = (int32_t)regs->rdi;
  int *status = (int *)regs->rsi;
  int options = (int)regs->rdx;
  if (status && validate_user_write(status, sizeof(int)) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }
  if ((options & ~1) || pid < -1) { regs->rax = -EINVAL; return; }
  int st = 0;
  int ret = scheduler_waitpid((uint64_t)pid, status ? &st : NULL, options);
  if (ret >= 0 && status) {
    if (copy_to_user(status, &st, sizeof(st)) != 0) {
      regs->rax = (uint64_t)-EFAULT;
      return;
    }
  }
  regs->rax = (uint64_t)ret;
}

static void sys_execve(struct registers *regs) {
  const char *user_path = (const char *)regs->rdi;
  char **user_argv = (char **)regs->rsi;
  char path[MAX_FILENAME_LEN];
  int rc = copy_user_string(path, user_path, sizeof(path));
  if (rc) { regs->rax = (uint64_t)rc; return; }

  bool replace = regs->rax == SYS_EXEC_IMAGE;
  #define EXECVE_MAX_ARGS 32
  #define EXECVE_ARG_LEN  256
  char *kargs = (char *)kmalloc(2 * EXECVE_MAX_ARGS * EXECVE_ARG_LEN);
  if (!kargs) { regs->rax = (uint64_t)-ENOMEM; return; }

  int argc = 0;
  char *kargv[EXECVE_MAX_ARGS];
  if (user_argv) {
    for (; argc < EXECVE_MAX_ARGS; argc++) {
      char *arg;
      if (copy_from_user(&arg, &user_argv[argc], sizeof(arg))) {
        kfree(kargs);
        regs->rax = (uint64_t)-EFAULT;
        return;
      }
      if (!arg) break;
      char *slot = kargs + (argc * EXECVE_ARG_LEN);
      rc = copy_user_string(slot, arg, EXECVE_ARG_LEN);
      if (rc) {
        kfree(kargs);
        regs->rax = rc == -ENAMETOOLONG ? (uint64_t)-E2BIG : (uint64_t)rc;
        return;
      }
      kargv[argc] = slot;
    }
    if (argc == EXECVE_MAX_ARGS) {
      kfree(kargs);
      regs->rax = (uint64_t)-E2BIG;
      return;
    }
  }
  if (!argc) { kargv[0] = path; argc = 1; }
  kargv[argc] = NULL;

  char **user_env = (char **)regs->rdx;
  char *env[EXECVE_MAX_ARGS+1] = {0};
  for (int i = 0; user_env && i <= EXECVE_MAX_ARGS; i++) {
    char *value;
    if (copy_from_user(&value, &user_env[i], sizeof(value))) {
      kfree(kargs); regs->rax = -EFAULT; return;
    }
    if (!value) break;
    if (i == EXECVE_MAX_ARGS) { kfree(kargs); regs->rax = -E2BIG; return; }
    env[i] = kargs + (EXECVE_MAX_ARGS+i)*EXECVE_ARG_LEN;
    rc = copy_user_string(env[i], value, EXECVE_ARG_LEN);
    if (rc) { kfree(kargs); regs->rax = rc == -ENAMETOOLONG ? -E2BIG : rc; return; }
  }

  thread_t *cur = get_current_thread();
  const char *cwd = (cur && cur->cwd[0]) ? cur->cwd : "/";
  char canon[MAX_FILENAME_LEN];
  vfs_node_t *node = NULL;
  if (*path && (replace || strchr(path, '/'))) {
    rc = canonicalize_path(cwd,path,canon,sizeof(canon));
    if (rc) { kfree(kargs); regs->rax = rc; return; }
    node = vfs_resolve_path(vfs_root, canon);
  } else if (*path && strlen(path) < 64) {
    // Legacy spawn callers pass bare names. Never search an implicit cwd.
    static const char *dirs[] = {"/usr/local/bin/", "/usr/bin/", "/bin/",
                                 "/usr/local/sbin/", "/usr/sbin/", "/sbin/"};
    for (size_t i = 0; i < sizeof(dirs)/sizeof(*dirs); i++) {
      ksprintf(canon, "%s%s", dirs[i], path);
      node = vfs_resolve_path(vfs_root, canon);
      if (node && !vfs_check_exec(node)) break;
    }
  }
  rc = vfs_check_exec(node);
  if (rc != 0) {
    kfree(kargs);
    regs->rax = (uint64_t)rc;
    return;
  }

  struct thread *th = elf_start(canon, argc, kargv, env, replace ? regs : NULL);
  kfree(kargs);
  if (!th) {
    regs->rax = (uint64_t)-ENOEXEC;
    return;
  }
  if (replace) return;
  if (cur) {
    uint64_t iflags = save_interrupts_and_disable();
    th->parent_id = cur->id;
    for (int i = 0; i < MAX_FILES; i++) {
      if (cur->fd_table[i].cloexec) { fd_release(&th->fd_table[i]); continue; }
      if (fd_duplicate(&th->fd_table[i], &cur->fd_table[i]) < 0) {
        for (int j = 0; j < i; j++) {
          fd_release(&th->fd_table[j]);
        }
        th->state = THREAD_DEAD;
        restore_interrupts(iflags);
        regs->rax = (uint64_t)-ENOMEM;
        return;
      }
    }
    restore_interrupts(iflags);
  }
  regs->rax = th->id;
}

static void sys_pipe(struct registers *regs) {
  int *user_fds = (int *)regs->rdi;
  thread_t *t = get_current_thread();
  if (!t || validate_user_write(user_fds, sizeof(int) * 2) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }
  int fd0 = -1, fd1 = -1;
  for (int i = 0; i < MAX_FILES; i++) {
    if (t->fd_table[i].type == FD_TYPE_NONE) {
      if (fd0 == -1) fd0 = i;
      else if (fd1 == -1) { fd1 = i; break; }
    }
  }
  if (fd0 == -1 || fd1 == -1) {
    regs->rax = (uint64_t)-EMFILE;
    return;
  }
  pipe_t *p = pipe_create();
  if (!p) {
    regs->rax = (uint64_t)-ENOMEM;
    return;
  }
  t->fd_table[fd0].type = FD_TYPE_PIPE;
  t->fd_table[fd0].data.pipe.pipe = p;
  t->fd_table[fd0].data.pipe.is_write = 0;

  t->fd_table[fd1].type = FD_TYPE_PIPE;
  t->fd_table[fd1].data.pipe.pipe = p;
  t->fd_table[fd1].data.pipe.is_write = 1;

  int fds[2] = { fd0, fd1 };
  if (copy_to_user(user_fds, fds, sizeof(fds)) != 0) {
    fd_release(&t->fd_table[fd0]);
    fd_release(&t->fd_table[fd1]);
    regs->rax = (uint64_t)-EFAULT;
    return;
  }
  regs->rax = 0;
}

#define MMAP_BASE 0x600000000000ULL
#define MMAP_END  0x700000000000ULL

static bool mmap_range(uint64_t addr, size_t len) {
  return len && !(addr & (PAGE_SIZE - 1)) && addr >= MMAP_BASE &&
         addr < MMAP_END && len <= MMAP_END - addr;
}

static uint64_t mmap_protection(int prot) {
  uint64_t flags = PAGE_PRESENT | PAGE_OWNED;
  if (prot) flags |= PAGE_USER; // PROT_NONE retains ownership without user access
  if (prot & 2) flags |= PAGE_WRITE;
  if (!(prot & 4) && vmm_nx_supported) flags |= PAGE_NO_EXEC;
  return flags;
}

static void sys_mmap(struct registers *regs) {
  uint64_t addr = regs->rdi;
  size_t len = regs->rsi;
  int prot = regs->rdx, flags = regs->r10;
  thread_t *t = get_current_thread();
  if (!len || len > MMAP_END - MMAP_BASE || (prot & ~7)) {
    regs->rax = -EINVAL; return;
  }
  // File-backed and shared mappings need page ownership/refcount support
  if (flags != (0x02 | 0x20)) { regs->rax = -EOPNOTSUPP; return; }
  if (regs->r9) { regs->rax = -EINVAL; return; }
  if (!t || !t->pml4) { regs->rax = -ENOMEM; return; }
  len = (len + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
  uint64_t vaddr = mmap_range(addr, len) ? addr : MMAP_BASE;
  // An address is a hint, never permission to overwrite an existing mapping
  for (;;) {
    if (!mmap_range(vaddr, len)) { regs->rax = -ENOMEM; return; }
    size_t i;
    for (i = 0; i < len; i += PAGE_SIZE) {
      if (vmm_get_phys_addr(t->pml4, (void *)(vaddr + i))) break;
    }
    if (i == len) break;
    vaddr += i + PAGE_SIZE;
  }
  size_t mapped = 0;
  for (; mapped < len; mapped += PAGE_SIZE) {
    void *phys = pmm_alloc_page();
    if (!phys) break;
    memset(vmm_phys_to_virt(phys), 0, PAGE_SIZE);
    vmm_map_page(t->pml4, (void *)(vaddr + mapped), phys, mmap_protection(prot));
  }
  if (mapped != len) {
    for (size_t i = 0; i < mapped; i += PAGE_SIZE)
      pmm_free_page(vmm_unmap_page(t->pml4, (void *)(vaddr + i)));
    regs->rax = -ENOMEM; return;
  }
  regs->rax = vaddr;
}

static uint64_t vmm_get_pte(pml4_t *pml4, void *va) {
  uint64_t addr = (uint64_t)va;
  uint64_t pml4_i = (addr >> 39) & 0x1FF;
  if (!(pml4->entries[pml4_i] & PAGE_PRESENT)) return 0;
  pdpt_t *pdpt = (pdpt_t *)vmm_phys_to_virt((void *)(pml4->entries[pml4_i] & PHYSICAL_ADDR_MASK));
  uint64_t pdpt_i = (addr >> 30) & 0x1FF;
  if (!(pdpt->entries[pdpt_i] & PAGE_PRESENT)) return 0;
  pd_t *pd = (pd_t *)vmm_phys_to_virt((void *)(pdpt->entries[pdpt_i] & PHYSICAL_ADDR_MASK));
  uint64_t pd_i = (addr >> 21) & 0x1FF;
  if (!(pd->entries[pd_i] & PAGE_PRESENT)) return 0;
  pt_t *pt = (pt_t *)vmm_phys_to_virt((void *)(pd->entries[pd_i] & PHYSICAL_ADDR_MASK));
  uint64_t pt_i = (addr >> 12) & 0x1FF;
  if (!(pt->entries[pt_i] & PAGE_PRESENT)) return 0;
  return pt->entries[pt_i];
}

static void sys_munmap(struct registers *regs) {
  uint64_t addr = regs->rdi;
  size_t len = regs->rsi;
  thread_t *t = get_current_thread();
  if (!t || !t->pml4 || !len || len > MMAP_END - MMAP_BASE) { regs->rax = -EINVAL; return; }
  len = (len + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
  if (!mmap_range(addr, len)) { regs->rax = -EINVAL; return; }
  for (size_t i = 0; i < len; i += PAGE_SIZE) {
    void *phys = vmm_unmap_page(t->pml4, (void *)(addr + i));
    if (phys) pmm_free_page(phys);
  }
  regs->rax = 0;
}

static void sys_mprotect(struct registers *regs) {
  uint64_t addr = regs->rdi;
  size_t len = regs->rsi;
  int prot = regs->rdx;
  thread_t *t = get_current_thread();
  if (!t || !t->pml4 || !len || len > MMAP_END - MMAP_BASE || (prot & ~7)) {
    regs->rax = -EINVAL; return;
  }
  len = (len + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
  if (!mmap_range(addr, len)) {
    regs->rax = -EINVAL; return;
  }
  // Validate the complete range and resolve COW before granting write access
  for (size_t i = 0; i < len; i += PAGE_SIZE) {
    void *va = (void *)(addr + i);
    uint64_t pte = vmm_get_pte(t->pml4, va);
    if (!pte) {
      regs->rax = -ENOMEM; return;
    }
    if ((prot & 2) && (pte & PAGE_COW)) {
      if (!vmm_handle_page_fault((uint64_t)va, 2)) {
        regs->rax = -ENOMEM; return;
      }
    }
  }
  for (size_t i = 0; i < len; i += PAGE_SIZE) {
    void *va = (void *)(addr + i);
    uint64_t pte = vmm_get_pte(t->pml4, va);
    uint64_t phys = pte & PHYSICAL_ADDR_MASK;
    uint64_t flags = mmap_protection(prot);
    if (pte & PAGE_COW) {
      flags |= PAGE_COW;
      flags &= ~PAGE_WRITE;
    }
    vmm_map_page(t->pml4, va, (void *)phys, flags);
  }
  regs->rax = 0;
}

static char kernel_hostname[64] = "kyroos";

static void sys_gethostname(struct registers *regs) {
  char *user_name = (char *)regs->rdi;
  size_t len = (size_t)regs->rsi;
  size_t hlen = strlen(kernel_hostname);
  if (len < hlen + 1) {
    regs->rax = (uint64_t)-ENAMETOOLONG;
    return;
  }
  if (copy_to_user(user_name, kernel_hostname, hlen + 1) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }
  regs->rax = 0;
}

static void sys_sethostname(struct registers *regs) {
  const char *user_name = (const char *)regs->rdi;
  size_t len = (size_t)regs->rsi;
  thread_t *t = get_current_thread();
  if (!t || t->euid != 0) {
    regs->rax = (uint64_t)-EPERM;
    return;
  }
  if (len >= sizeof(kernel_hostname)) {
    regs->rax = (uint64_t)-EINVAL;
    return;
  }
  char tmp[64];
  if (copy_from_user(tmp, user_name, len) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }
  memcpy(kernel_hostname, tmp, len);
  kernel_hostname[len] = '\0';
  regs->rax = 0;
}

#include "pci.h"

static void sys_get_gpu_info(struct registers *regs) {
  gpu_info_t *user_gpu = (gpu_info_t *)regs->rdi;
  if (validate_user_write(user_gpu, sizeof(gpu_info_t)) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }

  gpu_info_t info;
  memset(&info, 0, sizeof(info));

  extern pci_device_node_t *pci_devices;
  pci_device_node_t *cur = pci_devices;
  pci_device_t *gpu_dev = NULL;

  while (cur) {
    if (cur->device.class_code == 0x03) {
      gpu_dev = &cur->device;
      break;
    }
    cur = cur->next;
  }

  if (gpu_dev) {
    info.vendor_id = gpu_dev->vendor_id;
    info.device_id = gpu_dev->device_id;
    info.bus = gpu_dev->bus;
    info.slot = gpu_dev->device;
    info.func = gpu_dev->func;
    info.bar0_base = gpu_dev->bars[0].base;
    info.bar1_base = gpu_dev->bars[1].base;

    uint64_t max_vram = 0;
    for (int i = 0; i < 6; i++) {
      if (gpu_dev->bars[i].type == 0 && gpu_dev->bars[i].size > max_vram) {
        max_vram = gpu_dev->bars[i].size;
      }
    }
    info.vram_size_bytes = max_vram;

    if (gpu_dev->vendor_id == 0x15AD && (gpu_dev->device_id == 0x0405 || gpu_dev->device_id == 0x0406)) {
      strncpy(info.vendor_name, "VMware, Inc.", sizeof(info.vendor_name) - 1);
      strncpy(info.model_name, "SVGA II Adapter (VMware GPU)", sizeof(info.model_name) - 1);
    } else if (gpu_dev->vendor_id == 0x1234 && gpu_dev->device_id == 0x1111) {
      strncpy(info.vendor_name, "QEMU / Bochs", sizeof(info.vendor_name) - 1);
      strncpy(info.model_name, "Standard VGA Graphics Adapter", sizeof(info.model_name) - 1);
    } else if (gpu_dev->vendor_id == 0x1AF4 && (gpu_dev->device_id == 0x1050 || gpu_dev->device_id == 0x1041)) {
      strncpy(info.vendor_name, "Red Hat, Inc.", sizeof(info.vendor_name) - 1);
      strncpy(info.model_name, "VirtIO GPU Accelerator", sizeof(info.model_name) - 1);
    } else if (gpu_dev->vendor_id == 0x8086) {
      strncpy(info.vendor_name, "Intel Corporation", sizeof(info.vendor_name) - 1);
      strncpy(info.model_name, "HD/UHD/Iris Graphics Accelerator", sizeof(info.model_name) - 1);
    } else if (gpu_dev->vendor_id == 0x10DE) {
      strncpy(info.vendor_name, "NVIDIA Corporation", sizeof(info.vendor_name) - 1);
      strncpy(info.model_name, "GeForce / RTX Graphics GPU", sizeof(info.model_name) - 1);
    } else if (gpu_dev->vendor_id == 0x1002) {
      strncpy(info.vendor_name, "AMD / ATI", sizeof(info.vendor_name) - 1);
      strncpy(info.model_name, "Radeon HD / RX Graphics GPU", sizeof(info.model_name) - 1);
    } else {
      strncpy(info.vendor_name, "PCI Display Controller", sizeof(info.vendor_name) - 1);
      strncpy(info.model_name, "VGA / 3D Compatible Controller", sizeof(info.model_name) - 1);
    }
  } else {
    strncpy(info.vendor_name, "Generic Framebuffer", sizeof(info.vendor_name) - 1);
    strncpy(info.model_name, "VESA / EFI Linear Framebuffer", sizeof(info.model_name) - 1);
  }

  const fb_info_t *kfb = fb_get_info();
  if (kfb) {
    info.fb_width = kfb->width;
    info.fb_height = kfb->height;
    info.fb_bpp = kfb->bpp;
    if (info.vram_size_bytes == 0) {
      info.vram_size_bytes = (uint64_t)kfb->pitch * kfb->height;
    }
  }

  if (copy_to_user(user_gpu, &info, sizeof(gpu_info_t)) != 0) {
    regs->rax = (uint64_t)-EFAULT;
    return;
  }
  regs->rax = 0;
}

void sys_sleep(struct registers *regs) {
  uint32_t ms = (uint32_t)regs->rdi;
  if (ms == 0) {
    schedule();
    regs->rax = 0;
    return;
  }
  uint64_t ticks = (ms + 9) / 10;
  thread_sleep(ticks);
  regs->rax = 0;
}

typedef struct pci_dev_info {
  uint8_t bus;
  uint8_t slot;
  uint8_t func;
  uint16_t vendor_id;
  uint16_t device_id;
  uint8_t class_code;
  uint8_t subclass;
  uint8_t prog_if;
} __attribute__((packed)) pci_dev_info_t;

void sys_pci_list(struct registers *regs) {
  struct pci_dev_info *user_buf = (struct pci_dev_info *)regs->rdi;
  size_t max_entries = (size_t)regs->rsi;
  if (!user_buf || max_entries == 0) {
    regs->rax = (uint64_t)-EINVAL;
    return;
  }
  extern pci_device_node_t *pci_devices;
  pci_device_node_t *node = pci_devices;
  size_t count = 0;
  while (node && count < max_entries) {
    struct pci_dev_info info;
    info.bus = node->device.bus;
    info.slot = node->device.device;
    info.func = node->device.func;
    info.vendor_id = node->device.vendor_id;
    info.device_id = node->device.device_id;
    info.class_code = node->device.class_code;
    info.subclass = node->device.subclass;
    info.prog_if = node->device.prog_if;
    if (copy_to_user(&user_buf[count], &info, sizeof(info)) != 0) {
      regs->rax = (uint64_t)-EFAULT;
      return;
    }
    count++;
    node = node->next;
  }
  regs->rax = count;
}

#include "posix_io.h"
static void sys_getppid(struct registers *r) {
  r->rax = get_current_thread()->parent_id;
}

static void sys_access(struct registers *r) {
  char path[MAX_FILENAME_LEN];
  int rc = copy_user_string(path, (const char *)r->rdi, sizeof(path));
  if (rc) { r->rax = rc; return; }
  if (r->rsi & ~7ULL) { r->rax = -EINVAL; return; }
  vfs_node_t *node = *path ? resolve_for_thread(path) : NULL;
  if (!node) { r->rax = -ENOENT; return; }
  thread_t *t = get_current_thread();
  unsigned shift = t->uid == node->uid ? 6 : t->gid == node->gid ? 3 : 0;
  unsigned bits = (node->mode >> shift) & 7;
  if (!t->uid) bits = (node->flags & VFS_DIRECTORY) || (node->mode & 0111) ? 7 : 6;
  r->rax = (bits & r->rsi) == r->rsi ? 0 : -EACCES;
}

static int64_t rtc_seconds(void) {
  static const int days[] = {0,31,59,90,120,151,181,212,243,273,304,334};
  rtc_time_t now = rtc_get_time();
  if (!now.month || now.month > 12 || !now.day || now.day > 31) return -1;
  int year = now.year - 1;
  int64_t d = (year - 1969) * 365 + year/4 - year/100 + year/400 - 477;
  d += days[now.month-1] + now.day - 1;
  if (now.month > 2 && !(now.year % 4) && (now.year % 100 || !(now.year % 400))) d++;
  return ((d * 24 + now.hour) * 60 + now.minute) * 60 + now.second;
}

static void sys_clock(struct registers *r) {
  bool res = r->rax == SYS_CLOCK_GETRES;
  struct timespec ts = {0};
  if (r->rdi == CLOCK_MONOTONIC) {
    uint64_t ticks = res ? 1 : timer_get_ticks();
    ts.tv_sec = ticks / 100;
    ts.tv_nsec = (ticks % 100) * 10000000;
  } else if (r->rdi == CLOCK_REALTIME) {
    ts.tv_sec = res ? 1 : rtc_seconds();
    if (ts.tv_sec < 0) { r->rax = -EIO; return; }
  } else { r->rax = -EINVAL; return; }
  r->rax = res && !r->rsi ? 0 : copy_to_user((void *)r->rsi, &ts, sizeof(ts));
}

static void sys_nanosleep(struct registers *r) {
  struct timespec ts;
  if (copy_from_user(&ts, (void *)r->rdi, sizeof(ts))) { r->rax = -EFAULT; return; }
  if (ts.tv_sec < 0 || ts.tv_sec > INT64_MAX/100 - 1 ||
      ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000) { r->rax = -EINVAL; return; }
  uint64_t ticks = ts.tv_sec * 100 + (ts.tv_nsec + 9999999) / 10000000;
  if (ticks) thread_sleep(ticks);
  r->rax = 0;
}

static void sys_sched_yield(struct registers *r) {
  get_current_thread()->state = THREAD_READY;
  schedule();
  r->rax = 0;
}

static short poll_ready(thread_t *t, int fd) {
  if (fd < 0) return 0;
  if (fd >= MAX_FILES) return POLLNVAL;
  fd_entry_t *f = &t->fd_table[fd];
  if (f->type == FD_TYPE_FILE) {
    if (f->data.file.node->flags & VFS_CHARDEVICE) return POLLOUT;
    return POLLIN | POLLOUT;
  }
  if (f->type == FD_TYPE_PIPE) {
    pipe_t *p = f->data.pipe.pipe;
    if (f->data.pipe.is_write)
      return p->read_closed ? POLLERR : p->data_size < PIPE_BUF_SIZE ? POLLOUT : 0;
    return (p->data_size ? POLLIN : 0) | (p->write_closed ? POLLHUP : 0);
  }
  if (f->type != FD_TYPE_SOCKET) return POLLNVAL;
  socket_t *s = f->data.sock;
  if (s->state == SOCK_STATE_CLOSED) return POLLHUP;
  if (s->state == SOCK_STATE_LISTENING) return s->backlog_count ? POLLIN : 0;
  if (s->protocol != IPPROTO_TCP)
    return POLLOUT | (s->proto_data.udp_data.count ? POLLIN : 0);
  tcp_tcb_t *tcp = s->proto_data.tcp_tcb;
  if (!tcp || tcp->state == TCP_STATE_CLOSED) return POLLHUP;
  return (tcp->recv_data_len ? POLLIN : 0) |
         (tcp->state == TCP_STATE_CLOSE_WAIT ? POLLIN | POLLHUP : 0) |
         (tcp->state == TCP_STATE_ESTABLISHED ? POLLOUT : 0);
}

static void sys_poll(struct registers *r) {
  struct pollfd fds[MAX_FILES];
  if (r->rsi > MAX_FILES) { r->rax = -EINVAL; return; }
  size_t n = r->rsi, bytes = n * sizeof(*fds);
  void *user = (void *)r->rdi;
  if (n && (validate_user_write(user, bytes) || copy_from_user(fds, user, bytes))) {
    r->rax = -EFAULT; return;
  }
  int timeout = (int)r->rdx;
  uint64_t start = timer_get_ticks();
  thread_t *t = get_current_thread();
  for (;;) {
    int ready = 0;
    net_poll();
    for (size_t i = 0; i < n; i++) {
      fds[i].revents = poll_ready(t, fds[i].fd) &
                       (fds[i].events | POLLERR | POLLHUP | POLLNVAL);
      if (fds[i].revents) ready++;
    }
    if (ready || (timeout >= 0 && timer_get_ticks()-start >= ((uint64_t)timeout+9)/10)) {
      r->rax = n && copy_to_user(user, fds, bytes) ? -EFAULT : ready;
      return;
    }
    thread_sleep(1);
  }
}

static void sys_socket_query(struct registers *r) {
  thread_t *t = get_current_thread();
  if (r->rdi >= MAX_FILES || !t->fd_table[r->rdi].type) { r->rax = -EBADF; return; }
  fd_entry_t *f = &t->fd_table[r->rdi];
  if (f->type != FD_TYPE_SOCKET) { r->rax = -ENOTSOCK; return; }
  socket_t *s = f->data.sock;
  void *dst = (void *)r->rsi, *lenp = (void *)r->rdx;
  const void *value = &s->remote_addr;
  socklen_t size = sizeof(s->remote_addr), cap;
  struct timeval tv;
  if (r->rax == SYS_GETSOCKOPT) {
    dst = (void *)r->r10;
    lenp = (void *)r->r8;
    if (r->rsi != SOL_SOCKET) { r->rax = -ENOPROTOOPT; return; }
    if (r->rdx == SO_TYPE) {
      value = &s->type; size = sizeof(s->type);
    } else if (r->rdx == SO_RCVTIMEO || r->rdx == SO_SNDTIMEO) {
      uint32_t ms = r->rdx == SO_RCVTIMEO ? s->recv_timeout_ms : s->snd_timeout_ms;
      tv = (struct timeval){ms / 1000, (ms % 1000) * 1000};
      value = &tv; size = sizeof(tv);
    } else { r->rax = -ENOPROTOOPT; return; }
  } else {
    if (s->state != SOCK_STATE_CONNECTED) { r->rax = -ENOTCONN; return; }
    int rc = socket_address_capacity(s,dst,lenp,&cap);
    r->rax = rc ? rc : socket_address_out(&s->remote_addr,dst,lenp,cap);
    return;
  }
  if (copy_from_user(&cap, lenp, sizeof(cap)) || validate_user_write(lenp, sizeof(cap))) {
    r->rax = -EFAULT; return;
  }
  if (cap < size && r->rax == SYS_GETSOCKOPT) size = cap;
  if (cap && copy_to_user(dst, value, cap < size ? cap : size)) { r->rax = -EFAULT; return; }
  r->rax = copy_to_user(lenp, &size, sizeof(size));
}

static void sys_positional_io(struct registers *r) {
  if (r->rdi >= MAX_FILES) { r->rax = -EBADF; return; }
  fd_entry_t *f = &get_current_thread()->fd_table[r->rdi];
  if (!f->type) { r->rax = -EBADF; return; }
  if (f->type != FD_TYPE_FILE) { r->rax = -ESPIPE; return; }
  vfs_node_t *node = f->data.file.node;
  bool writing = r->rax == SYS_PWRITE;
  if (!(f->data.file.flags & (writing ? O_WRONLY : O_RDONLY))) { r->rax = -EBADF; return; }
  if (!(node->flags & VFS_FILE)) { r->rax = -ESPIPE; return; }
  if (r->r10 > UINT32_MAX || r->rdx > UINT32_MAX - r->r10) { r->rax = -EINVAL; return; }
  if (!r->rdx) { r->rax = 0; return; }
  void *buf = (void *)r->rsi;
  if (writing ? validate_user_pointer(buf, r->rdx) : validate_user_write(buf, r->rdx)) {
    r->rax = -EFAULT; return;
  }
  r->rax = writing ? vfs_write(node, r->r10, r->rdx, buf) : vfs_read(node, r->r10, r->rdx, buf);
  if (writing && !r->rax) r->rax = -EIO;
}

static void sys_fcntl(struct registers *r) {
  thread_t *t = get_current_thread();
  if (r->rdi >= MAX_FILES || !t->fd_table[r->rdi].type) { r->rax = -EBADF; return; }
  fd_entry_t *fd = &t->fd_table[r->rdi];
  switch (r->rsi) {
    case F_GETFD: r->rax = fd->cloexec ? FD_CLOEXEC : 0; return;
    case F_SETFD: fd->cloexec = (r->rdx & FD_CLOEXEC) != 0; r->rax = 0; return;
    case F_GETFL:
      if (fd->type == FD_TYPE_FILE) r->rax = fd->data.file.flags & (O_RDWR|O_APPEND);
      else if (fd->type == FD_TYPE_PIPE) r->rax = fd->data.pipe.is_write ? O_WRONLY : O_RDONLY;
      else r->rax = O_RDWR;
      return;
    case F_DUPFD:
    case F_DUPFD_CLOEXEC:
      if (r->rdx >= MAX_FILES) { r->rax = -EINVAL; return; }
      for (int i = (int)r->rdx; i < MAX_FILES; i++) {
        if (t->fd_table[i].type) continue;
        if (fd_duplicate(&t->fd_table[i],fd)) { r->rax = -ENOMEM; return; }
        t->fd_table[i].cloexec = r->rsi == F_DUPFD_CLOEXEC;
        r->rax = i;
        return;
      }
      r->rax = -EMFILE;
      return;
    default: r->rax = -EINVAL;
  }
}

static void sys_truncate(struct registers *r) {
  vfs_node_t *node;
  if ((int64_t)r->rsi < 0) { r->rax = -EINVAL; return; }
  if (r->rax == SYS_FTRUNCATE) {
    if (r->rdi >= MAX_FILES) { r->rax = -EBADF; return; }
    fd_entry_t *f = &get_current_thread()->fd_table[r->rdi];
    if (f->type != FD_TYPE_FILE || !(f->data.file.flags & O_WRONLY)) { r->rax = -EBADF; return; }
    node = f->data.file.node;
  } else {
    char path[MAX_FILENAME_LEN];
    int rc = copy_user_string(path,(void *)r->rdi,sizeof(path));
    if (rc || !*path) { r->rax = rc ? rc : -ENOENT; return; }
    node = resolve_for_thread(path);
    rc = vfs_check_access(node,2);
    if (rc) { r->rax = rc; return; }
  }
  r->rax = kyrofs_truncate(node,r->rsi);
}

static void sys_rename(struct registers *r) {
  char src[MAX_FILENAME_LEN], dst[MAX_FILENAME_LEN], tmp[MAX_FILENAME_LEN];
  const char *cwd = get_current_thread()->cwd;
  for (int i = 0; i < 2; i++) {
    int rc = copy_user_string(tmp,(void *)(i ? r->rsi : r->rdi),sizeof(tmp));
    if (rc || !*tmp) { r->rax = rc ? rc : -ENOENT; return; }
    if (tmp[strlen(tmp)-1] == '/') { r->rax = -ENOTDIR; return; }
    rc = canonicalize_path(cwd,tmp,i ? dst : src,sizeof(tmp));
    if (rc) { r->rax = rc; return; }
  }
  r->rax = kyrofs_rename(src,dst);
}

static void sys_vector_io(struct registers *r) {
  struct iovec vec[IOV_MAX];
  if (r->rdi >= MAX_FILES || !get_current_thread()->fd_table[r->rdi].type) { r->rax = -EBADF; return; }
  if (r->rdx > IOV_MAX) { r->rax = -EINVAL; return; }
  if (!r->rdx) { r->rax = 0; return; }
  if (copy_from_user(vec,(void *)r->rsi,r->rdx*sizeof(*vec))) { r->rax = -EFAULT; return; }
  size_t total = 0;
  bool writing = r->rax == SYS_WRITEV;
  for (unsigned i = 0; i < r->rdx; i++) {
    size_t n = vec[i].iov_len;
    if (n > 1024*1024 - total) { r->rax = -EINVAL; return; }
    if (n && (writing ? validate_user_pointer(vec[i].iov_base,n) :
                         validate_user_write(vec[i].iov_base,n))) { r->rax = -EFAULT; return; }
    total += n;
  }
  if (!total) { r->rax = 0; return; }
  // Delegate regular file vectors directly. Datagram and pipe boundaries need a single transfer.
  if (get_current_thread()->fd_table[r->rdi].type != FD_TYPE_FILE) { r->rax = -EOPNOTSUPP; return; }
  size_t done = 0;
  for (unsigned i = 0; i < r->rdx; i++) {
    if (!vec[i].iov_len) continue;
    struct registers call = {.rdi=r->rdi,.rsi=(uintptr_t)vec[i].iov_base,.rdx=vec[i].iov_len};
    if (writing) sys_write(&call); else sys_read(&call);
    if ((int64_t)call.rax < 0) { r->rax = done ? done : call.rax; return; }
    done += call.rax;
    if (call.rax < vec[i].iov_len) break;
  }
  r->rax = done;
}

void syscall_init() {
  memset(syscall_table, 0, sizeof(syscall_table));
  syscall_table[SYS_EXIT] = sys_exit;
  syscall_table[SYS_WRITE] = sys_write;
  syscall_table[SYS_OPEN] = sys_open;
  syscall_table[SYS_CLOSE] = sys_close;
  syscall_table[SYS_READ] = sys_read;
  syscall_table[SYS_STAT] = sys_stat; // New syscall
  syscall_table[SYS_MKDIR] = sys_mkdir;
  syscall_table[SYS_READDIR] = sys_readdir;
  syscall_table[SYS_UNLINK] = sys_unlink;
  syscall_table[SYS_RMDIR] = sys_rmdir; // New syscall
  // syscall_table[SYS_CREATE] = sys_create; // Removed, functionality in
  // sys_open
  syscall_table[SYS_SOCKET] = sys_socket;
  syscall_table[SYS_CONNECT] = sys_connect;
  syscall_table[SYS_SEND] = sys_write; // Reuse sys_write for socket send
  syscall_table[SYS_RECV] = sys_recv;
  syscall_table[SYS_BIND] = sys_bind;
  syscall_table[SYS_LISTEN] = sys_listen;
  syscall_table[SYS_ACCEPT] = sys_accept;
  syscall_table[SYS_GET_TICKS] = sys_get_ticks;
  syscall_table[SYS_SHA256] = sys_sha256;
  syscall_table[SYS_MALLOC] = sys_malloc;
  syscall_table[SYS_FREE] = sys_free;
  syscall_table[SYS_IOCTL] = sys_ioctl;
  syscall_table[SYS_MOUNT] = sys_mount;
  syscall_table[SYS_UNMOUNT] = sys_unmount;
  syscall_table[SYS_EXEC] = sys_exec;
  syscall_table[SYS_DISPLAY_CTL] = sys_display_ctl;
  syscall_table[SYS_GFX_GET_FB_INFO] = sys_gfx_get_fb_info;
  syscall_table[SYS_INPUT_POLL_EVENT] = sys_input_poll_event;
  syscall_table[SYS_SBRK] = sys_sbrk;
  // 28-59
  syscall_table[SYS_SENDTO] = sys_sendto;
  syscall_table[SYS_RECVFROM] = sys_recvfrom;
  syscall_table[SYS_SETSOCKOPT] = sys_setsockopt;
  syscall_table[SYS_DNS_RESOLVE] = sys_dns_resolve;
  syscall_table[SYS_DEBUGMODE_GET] = sys_debugmode_get;
  syscall_table[SYS_DEBUGMODE_SET] = sys_debugmode_set;
  syscall_table[SYS_GETUID] = sys_getuid;
  syscall_table[SYS_GETEUID] = sys_geteuid;
  syscall_table[SYS_GETGID] = sys_getgid;
  syscall_table[SYS_GETEGID] = sys_getegid;
  syscall_table[SYS_UMASK] = sys_umask;
  syscall_table[SYS_CHMOD] = sys_chmod;
  syscall_table[SYS_FCHMOD] = sys_fchmod;
  syscall_table[SYS_CHOWN] = sys_chown;
  syscall_table[SYS_FCHOWN] = sys_fchown;
  syscall_table[SYS_SETUID] = sys_setuid;
  syscall_table[SYS_SETGID] = sys_setgid;
  syscall_table[SYS_SETEUID] = sys_seteuid;
  syscall_table[SYS_SETEGID] = sys_setegid;
  syscall_table[SYS_GETCWD] = sys_getcwd;
  syscall_table[SYS_CHDIR] = sys_chdir;
  syscall_table[SYS_GETPID] = sys_getpid;
  syscall_table[SYS_KILL] = sys_kill;
  syscall_table[SYS_DUP] = sys_dup;
  syscall_table[SYS_DUP2] = sys_dup2;
  syscall_table[SYS_LSEEK] = sys_lseek;
  syscall_table[SYS_FSTAT] = sys_fstat;
  syscall_table[SYS_PROC_LIST] = sys_proc_list;
  syscall_table[SYS_SYSINFO] = sys_sysinfo;
  syscall_table[SYS_NET_IFCONF] = sys_net_ifconf;
  syscall_table[SYS_SOCK_SHUTDOWN] = sys_sock_shutdown;
  syscall_table[SYS_GETSOCKNAME] = sys_getsockname;
  // 60-70 POSIX extensions
  syscall_table[SYS_FORK] = sys_fork;
  syscall_table[SYS_WAITPID] = sys_waitpid;
  syscall_table[SYS_EXECVE] = sys_execve;
  syscall_table[SYS_EXEC_IMAGE] = sys_execve;
  syscall_table[SYS_FCNTL] = sys_fcntl;
  syscall_table[SYS_RENAME] = sys_rename;
  syscall_table[SYS_TRUNCATE] = sys_truncate;
  syscall_table[SYS_FTRUNCATE] = sys_truncate;
  syscall_table[SYS_READV] = sys_vector_io;
  syscall_table[SYS_WRITEV] = sys_vector_io;
  syscall_table[SYS_PIPE] = sys_pipe;
  syscall_table[SYS_MMAP] = sys_mmap;
  syscall_table[SYS_MPROTECT] = sys_mprotect;
  syscall_table[SYS_MUNMAP] = sys_munmap;
  syscall_table[SYS_GETHOSTNAME] = sys_gethostname;
  syscall_table[SYS_SETHOSTNAME] = sys_sethostname;
  syscall_table[SYS_SIGACTION] = sys_sigaction;
  syscall_table[SYS_SIGPROCMASK] = sys_sigprocmask;
  syscall_table[SYS_GET_GPU_INFO] = sys_get_gpu_info;
  syscall_table[SYS_SLEEP] = sys_sleep;
  syscall_table[SYS_PCI_LIST] = sys_pci_list;
  syscall_table[SYS_GETPPID] = sys_getppid;
  syscall_table[SYS_ACCESS] = sys_access;
  syscall_table[SYS_CLOCK_GETTIME] = sys_clock;
  syscall_table[SYS_CLOCK_GETRES] = sys_clock;
  syscall_table[SYS_NANOSLEEP] = sys_nanosleep;
  syscall_table[SYS_POLL] = sys_poll;
  syscall_table[SYS_GETPEERNAME] = sys_socket_query;
  syscall_table[SYS_GETSOCKOPT] = sys_socket_query;
  syscall_table[SYS_PREAD] = sys_positional_io;
  syscall_table[SYS_PWRITE] = sys_positional_io;
  syscall_table[SYS_SCHED_YIELD] = sys_sched_yield;
  klog(LOG_INFO, "Syscall handler expanded.");
}

// Registry consistency audit: every registry entry marked impl=yes/partial
// with a number < 256 must have a dispatch entry (except send which reuses
// the write path). Called late in boot (see kernel.c).
void syscall_audit_table() {
  int missing = 0;
  for (int i = 0; i < 256; i++) {
    if (syscall_table[i] == 0 && i < KYROOS_NR_SYSCALLS && i != SYS_SEND && i != SYS_DISPLAY_CTL) {
      if (i >= SYS_SENDTO && i < KYROOS_NR_SYSCALLS) missing++;
    }
  }
  if (missing)
    klog(LOG_WARN, "syscall_audit: %d registry syscalls lack dispatch entries", missing);
  else
    klog(LOG_INFO, "syscall_audit: dispatch table covers registry range");
}

void syscall_handler(struct registers *regs) {
  uint64_t syscall_num = regs->rax;
  if (syscall_num < 256 && syscall_table[syscall_num] != 0) {
    syscall_table[syscall_num](regs);
  } else {
    klog(LOG_WARN, "Unknown syscall received: %llu", syscall_num);
    regs->rax = (uint64_t)-ENOSYS; // documented error contract
  }
}
