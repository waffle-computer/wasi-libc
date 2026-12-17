// Copyright (c) 2015-2016 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <sys/uio.h>

#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <unistd.h>
#include <wasi/api.h>

#ifndef __wasip1__
#include <wasi/descriptor_table.h>
#include <common/errors.h>
#endif

#include <wasi/waffle_cancel.h>

#ifdef __wasip1__
#include <wasi/waffle_fork.h>
#endif

#ifdef __wasip1__
static_assert(offsetof(struct iovec, iov_base) ==
                  offsetof(__wasi_ciovec_t, buf),
              "Offset mismatch");
static_assert(sizeof(((struct iovec *)0)->iov_base) ==
                  sizeof(((__wasi_ciovec_t *)0)->buf),
              "Size mismatch");
static_assert(offsetof(struct iovec, iov_len) ==
                  offsetof(__wasi_ciovec_t, buf_len),
              "Offset mismatch");
static_assert(sizeof(((struct iovec *)0)->iov_len) ==
                  sizeof(((__wasi_ciovec_t *)0)->buf_len),
              "Size mismatch");
static_assert(sizeof(struct iovec) == sizeof(__wasi_ciovec_t),
              "Size mismatch");

static bool iovecs_empty(const struct iovec *iov, int iovcnt) {
  for (int i = 0; i < iovcnt; i++)
    if (iov[i].iov_len != 0)
      return false;
  return true;
}

// Linux's writev returns 0 for no bytes once the descriptor is open for
// writing, without reaching the file. Preview 1's fd_write also carries
// write(), which reaches a socket's send even for no bytes, so on a socket
// whose sends are shut an empty fd_write fails EPIPE and raises SIGPIPE. Answer
// here instead, after the check Linux makes first.
static ssize_t writev_nothing(int fildes) {
  // The entry test write(fd, "", 0) makes in its window.
  if (__waffle_cancel_interrupts()) {
    errno = EINTR;
    return -1;
  }
  __wasi_fdstat_t fds;
  __wasi_errno_t error = __wasi_fd_fdstat_get(fildes, &fds);
  if (error == 0 && (fds.fs_filetype == __WASI_FILETYPE_DIRECTORY ||
                     (fds.fs_rights_base & __WASI_RIGHTS_FD_WRITE) == 0))
    error = EBADF;
  if (error != 0) {
    errno = error;
    return -1;
  }
  return 0;
}
#endif

// writev without its cancellation point, for stdio.
ssize_t __writev_nocancel(int fildes, const struct iovec *iov, int iovcnt) {
  if (iovcnt < 0 || IOV_MAX < iovcnt) {
    errno = EINVAL;
    return -1;
  }

#if defined(__wasip1__)
  // Linux refuses more than IOV_MAX iovecs before it looks at their lengths.
  if (iovcnt > IOV_MAX) {
    errno = EINVAL;
    return -1;
  }
  if (iovecs_empty(iov, iovcnt))
    return writev_nothing(fildes);
  size_t bytes_written = 0;
  __wasi_errno_t error = WAFFLE_CANCEL_WINDOW(
      __WASI_ERRNO_INTR,
      __imported_wasi_snapshot_preview1_fd_write(
          fildes, (int32_t)iov, iovcnt, (int32_t)&bytes_written));
  if (error != 0) {
    if (error == EPIPE && __waffle_fork_check_pipe_landing)
      __waffle_fork_check_pipe_landing(EPIPE);
    errno = error == ENOTCAPABLE ? EBADF : error;
    return -1;
  }
  return bytes_written;
#elif defined(__wasip2__) || defined(__wasip3__) || defined(__webp2__)
  // Skip empty iovecs and then delegate to `read` with the first non-empty
  // iovec.
  while (iovcnt) {
    if (iov->iov_len != 0) {
      return write(fildes, iov->iov_base, iov->iov_len);
    }
    iovcnt--;
    iov++;
  }
  return write(fildes, NULL, 0);
#else
# error "Unsupported WASI version"
#endif
}

ssize_t writev(int fildes, const struct iovec *iov, int iovcnt) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      __writev_nocancel(fildes, iov, iovcnt));
}
