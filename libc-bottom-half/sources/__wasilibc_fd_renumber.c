#include <errno.h>
#include <unistd.h>
#include <wasi/api.h>
#include <wasi/libc.h>
#include <wasi/waffle_cancel.h>

#ifdef __wasip1__
#include <wasi/preopen_path.h>
#else
#include <wasi/descriptor_table.h>
#include <wasi/file_utils.h>
#endif

#ifdef __wasip1__
weak __wasi_errno_t __wasilibc_close_preopen_fd(int fd) {
  return __wasi_fd_close((__wasi_fd_t)fd);
}

weak __wasi_errno_t __wasilibc_renumber_preopen_fd(int fd, int newfd) {
  return __wasi_fd_renumber((__wasi_fd_t)fd, (__wasi_fd_t)newfd);
}

int __wasilibc_fd_renumber(int fd, int newfd) {
  __wasi_errno_t error = __wasilibc_renumber_preopen_fd(fd, newfd);
  if (error != 0) {
    errno = error;
    return -1;
  }
  return 0;
}
#endif

// close without its cancellation point, for stdio.
int __close_nocancel(int fd) {
#if defined(__wasip2__) || defined(__wasip3__)
  // Scan the preopen fds before making any changes.
  __wasilibc_populate_preopens();
#endif

#if defined(__wasip1__)
  __wasi_errno_t error = __wasilibc_close_preopen_fd(fd);
  if (error != 0) {
    errno = error;
    return -1;
  }
#elif defined(__wasip2__) || defined(__wasip3__) || defined(__webp2__)
  if (descriptor_table_remove(fd) < 0)
    return -1;
#else
#error "Unsupported WASI version"
#endif // __wasip2__

  return 0;
}

// close tests for cancellation on entry only, never after the descriptor is
// released.
int close(int fd) {
  __waffle_cancel_test_entry();
  return __close_nocancel(fd);
}

#if defined(__wasip2__) || defined(__wasip3__)
weak void __wasilibc_populate_preopens(void) {
  // This version does nothing. It may be overridden by a version which does
  // something if `__wasilibc_find_abspath` or `__wasilibc_find_relpath` are
  // used.
}
#endif
