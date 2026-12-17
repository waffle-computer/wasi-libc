// Copyright (c) 2015-2016 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <wasi/api.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>

#ifdef __wasip1__
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_locks.h>
#include <wasi/waffle_posix.h>
#include <wasi/waffle_process.h>

static int file_seals(int fd, int cmd, uint32_t seals) {
  if (fd < 0) {
    errno = EBADF;
    return -1;
  }

  __wasi_errno_t error = EINVAL;
  if (cmd == F_GET_SEALS && __waffle_fd_get_seals_hook)
    error = __waffle_fd_get_seals_hook(fd, &seals);
  if (cmd == F_ADD_SEALS && __waffle_fd_add_seals_hook)
    error = __waffle_fd_add_seals_hook(fd, seals);
  if (error) {
    errno = error;
    return -1;
  }
  return cmd == F_GET_SEALS ? (int)seals : 0;
}
#endif

#ifndef __wasip1__
#include <stddefer.h>
#include <wasi/descriptor_table.h>
#include <wasi/file_utils.h>
#include <common/errors.h>
#endif

int fcntl(int fildes, int cmd, ...) {
#if defined(__wasip2__) || defined(__wasip3__) || defined(__webp2__)
  descriptor_table_entry_t entry;
  if (descriptor_table_get(fildes, &entry) < 0)
    return -1;
  defer descriptor_table_entry_dec(entry);
#endif

  switch (cmd) {
#ifdef __wasip1__
    case F_GET_SEALS:
      return file_seals(fildes, cmd, 0);
    case F_ADD_SEALS: {
      va_list ap;
      va_start(ap, cmd);
      int seals = va_arg(ap, int);
      va_end(ap);
      return file_seals(fildes, cmd, seals);
    }
    case F_GETFD:
      return __waffle_fd_cloexec(fildes, WAFFLE_CLOEXEC_QUERY);
    case F_SETFD: {
      va_list ap;
      va_start(ap, cmd);
      int flags = va_arg(ap, int);
      va_end(ap);
      int mode = (flags & FD_CLOEXEC) != 0 ? WAFFLE_CLOEXEC_SET
                                           : WAFFLE_CLOEXEC_CLEAR;
      return __waffle_fd_cloexec(fildes, mode) < 0 ? -1 : 0;
    }
    case F_DUPFD:
    case F_DUPFD_CLOEXEC: {
      va_list ap;
      va_start(ap, cmd);
      int minfd = va_arg(ap, int);
      va_end(ap);
      if (minfd < 0) {
        errno = EINVAL;
        return -1;
      }
      return __waffle_fd_dupfd(fildes, minfd, cmd == F_DUPFD_CLOEXEC);
    }
#else
    case F_GETFD:
      // Act as if the close-on-exec flag is always set.
      return FD_CLOEXEC;
    case F_SETFD:
      // The close-on-exec flag is ignored.
      return 0;
#endif
    case F_GETFL: {

#if defined(__wasip1__)
      // Obtain the flags and the rights of the descriptor.
      __wasi_fdstat_t fds;
      __wasi_errno_t error = __wasi_fd_fdstat_get(fildes, &fds);
      if (error != 0) {
        errno = error;
        return -1;
      }

      // Roughly approximate the access mode by converting the rights.
      int oflags = fds.fs_flags;
      if ((fds.fs_rights_base &
           (__WASI_RIGHTS_FD_READ | __WASI_RIGHTS_FD_READDIR)) != 0) {
        if ((fds.fs_rights_base & __WASI_RIGHTS_FD_WRITE) != 0)
          oflags |= O_RDWR;
        else
          oflags |= O_RDONLY;
      } else if ((fds.fs_rights_base & __WASI_RIGHTS_FD_WRITE) != 0) {
        oflags |= O_WRONLY;
      } else {
        oflags |= O_SEARCH;
      }
      return oflags;
#elif defined(__wasip2__) || defined(__wasip3__) || defined(__webp2__)
      if (!entry.vtable->fcntl_getfl) {
        errno = EINVAL;
        return -1;
      }
      return entry.vtable->fcntl_getfl(entry.data);
#else
# error "Unknown WASI version"
#endif
    }
    case F_SETFL: {
      // Set new file descriptor flags.
      va_list ap;
      va_start(ap, cmd);
      int flags = va_arg(ap, int);
      va_end(ap);

#if defined(__wasip1__)
      __wasi_fdflags_t fs_flags = flags & 0xfff;
      __wasi_errno_t error =
          __wasi_fd_fdstat_set_flags(fildes, fs_flags);
      if (error != 0) {
        errno = error;
        return -1;
      }
#elif defined(__wasip2__) || defined(__wasip3__) || defined(__webp2__)
      if (!entry.vtable->fcntl_setfl) {
        errno = EINVAL;
        return -1;
      }
      return entry.vtable->fcntl_setfl(entry.data, flags);
#else
# error "Unknown WASI version"
#endif
      return 0;
    }
#if !defined(__wasip1__)
    case F_DUPFD:
    case F_DUPFD_CLOEXEC: {
      va_list ap;
      va_start(ap, cmd);
      int minfd = va_arg(ap, int);
      va_end(ap);
      return descriptor_table_dup(fildes, DUP_OP_DUPFD, minfd);
    }
#endif
    case F_GETLK:
    case F_SETLK:
    case F_SETLKW: {
#ifdef __wasip1__
      va_list ap;
      va_start(ap, cmd);
      struct flock *lock = va_arg(ap, struct flock *);
      va_end(ap);
      if (cmd != F_SETLKW)
        return __waffle_fd_lock(fildes, cmd, lock);
      // A waiting lock is a cancellation point, and lockf(F_LOCK) with it.
      int outer = __waffle_cancel_point_enter();
      return __waffle_cancel_point_finish(outer,
                                          __waffle_fd_lock(fildes, cmd, lock));
#else
      // POSIX advisory record locking is not supported by WASI.
      errno = ENOTSUP;
      return -1;
#endif
    }
    default:
      errno = EINVAL;
      return -1;
  }
}
