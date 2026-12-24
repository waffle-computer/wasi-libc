// Waffle's Linux inotify(7) wrappers over runtime_fs.inotify_*.
// Compiled with -ffunction-sections into libc.a so guests that never watch
// files pull zero runtime_fs inotify imports. Events are read with read(2).
#define _GNU_SOURCE
#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-inotify.c is only built for WASI preview 1"
#endif
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/inotify.h>
#include <wasi/preopen_path.h>
#include <wasi/waffle_posix.h>

#define RUNTIME_FS(name)                                                       \
  __attribute__((import_module("runtime_fs"), import_name(name)))

#define WAFFLE_IN_CLOEXEC 1
#define WAFFLE_IN_NONBLOCK 2

_Static_assert(sizeof(struct inotify_event) == 16 &&
                   offsetof(struct inotify_event, name) == 16,
               "struct inotify_event must be 16 bytes before the name");

RUNTIME_FS("inotify_init1") extern int32_t
__waffle_rf_inotify_init1(int32_t flags);
RUNTIME_FS("inotify_add_watch") extern int32_t
__waffle_rf_inotify_add_watch(int32_t fd, const char *path, size_t length,
                              uint32_t mask);
RUNTIME_FS("inotify_rm_watch") extern int32_t
__waffle_rf_inotify_rm_watch(int32_t fd, int32_t watch);

static int result(int32_t rc) {
  if (rc < 0) {
    errno = -rc;
    return -1;
  }
  return (int)rc;
}

int inotify_init(void) { return inotify_init1(0); }

int inotify_init1(int flags) {
  if ((flags & ~(IN_CLOEXEC | IN_NONBLOCK)) != 0) {
    errno = EINVAL;
    return -1;
  }
  int32_t wire_flags = 0;
  if ((flags & IN_CLOEXEC) != 0) wire_flags |= WAFFLE_IN_CLOEXEC;
  if ((flags & IN_NONBLOCK) != 0) wire_flags |= WAFFLE_IN_NONBLOCK;
  return result(__waffle_rf_inotify_init1(wire_flags));
}

int inotify_add_watch(int fd, const char *path, uint32_t mask) {
  if (path == NULL) {
    errno = EFAULT;
    return -1;
  }
  // The kernel takes a path and no directory. A plain link keeps the working
  // directory in libc, so the kernel gets the whole path.
  __WASILIBC_PATH(operand, AT_FDCWD, path);
  int is_relative = *path != '\0' && *path != '/';
  if (is_relative && !__waffle_kernel_cwd() &&
      __wasilibc_absolutize(&operand, NULL))
    return -1;
  return result(__waffle_rf_inotify_add_watch(fd, operand.name,
                                              strlen(operand.name), mask));
}

int inotify_rm_watch(int fd, int watch) {
  return result(__waffle_rf_inotify_rm_watch(fd, watch));
}
