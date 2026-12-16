// Waffle's advisory locks over the runtime_fs kernel imports. Linking
// waffle-locks.o replaces libc.a's ENOTSUP defaults for fcntl's F_GETLK,
// F_SETLK and F_SETLKW and for flock.
#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-locks.c is only built for WASI preview 1"
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <unistd.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_locks.h>

#define RUNTIME_FS(name)                                                       \
  __attribute__((import_module("runtime_fs"), import_name(name)))

RUNTIME_FS("fd_lock") extern int32_t
    __waffle_rf_fd_lock(uint32_t fd, uint32_t cmd, uint32_t type,
                        uint32_t whence, int64_t start, int64_t len,
                        void *conflict);
RUNTIME_FS("fd_flock") extern int32_t __waffle_rf_fd_flock(uint32_t fd,
                                                           uint32_t operation);

// The record runtime_fs.fd_lock writes for F_GETLK (docs/host-abi.md,
// "Byte-range locks"). Its type is F_UNLCK when nothing conflicts.
struct lock_conflict {
  uint32_t type;
  int32_t pid;
  int64_t start;
  int64_t len;
};

_Static_assert(F_SETLK == F_GETLK + 1 && F_SETLKW == F_GETLK + 2,
               "runtime_fs numbers F_GETLK, F_SETLK and F_SETLKW 0, 1 and 2");

static int fail(int32_t error) {
  errno = error;
  return -1;
}

int __waffle_fd_lock(int fd, int cmd, struct flock *lock) {
  if (fd < 0)
    return fail(EBADF);
  struct lock_conflict conflict = {0};
  // F_SETLKW's block (wasi/waffle_cancel.h).
  uint32_t type = (uint32_t)lock->l_type;
  uint32_t whence = (uint32_t)lock->l_whence;
  int32_t error = WAFFLE_CANCEL_WINDOW(
      EINTR,
      __waffle_rf_fd_lock((uint32_t)fd, (uint32_t)(cmd - F_GETLK), type, whence,
                          lock->l_start, lock->l_len, &conflict));
  if (error != 0)
    return fail(error);
  if (cmd != F_GETLK)
    return 0;
  // As on Linux, a free range changes only l_type.
  lock->l_type = (short)conflict.type;
  if (conflict.type == F_UNLCK)
    return 0;
  lock->l_whence = SEEK_SET;
  lock->l_start = conflict.start;
  lock->l_len = conflict.len;
  lock->l_pid = conflict.pid;
  return 0;
}

int __waffle_flock(int fd, int operation) {
  if (fd < 0)
    return fail(EBADF);
  int32_t error = __waffle_rf_fd_flock((uint32_t)fd, (uint32_t)operation);
  return error == 0 ? 0 : fail(error);
}
