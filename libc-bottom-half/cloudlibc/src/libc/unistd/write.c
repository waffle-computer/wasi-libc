// Copyright (c) 2015-2016 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <errno.h>
#include <unistd.h>
#include <wasi/api.h>

#ifdef __wasip1__
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_fork.h>
#endif

#ifndef __wasip1__
#include <stddefer.h>
#include <wasi/descriptor_table.h>
#include <wasi/file_utils.h>
#include <common/errors.h>
#include <time.h>
#include "lock.h"
#endif

#if defined(__wasip1__)
static ssize_t write_point(int fildes, const void *buf, size_t nbyte) {
  __wasi_ciovec_t iov = {.buf = buf, .buf_len = nbyte};
  size_t bytes_written;
  __wasi_errno_t error = WAFFLE_CANCEL_WINDOW(
      __WASI_ERRNO_INTR,
      __imported_wasi_snapshot_preview1_fd_write(
          fildes, (int32_t)&iov, 1, (int32_t)&bytes_written));
  if (error != 0) {
    if (error == EPIPE && __waffle_fork_check_pipe_landing)
      __waffle_fork_check_pipe_landing(EPIPE);
    errno = error == ENOTCAPABLE ? EBADF : error;
    return -1;
  }
  return bytes_written;
}

ssize_t write(int fildes, const void *buf, size_t nbyte) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      write_point(fildes, buf, nbyte));
}
#else
ssize_t write(int fildes, const void *buf, size_t nbyte) {
  descriptor_table_entry_t entry;
  if (descriptor_table_get(fildes, &entry) < 0)
    return -1;
  defer descriptor_table_entry_dec(entry);
#if defined(__wasip2__) || defined(__wasip3__)
  if (entry.vtable->get_write_stream) {
    wasi_write_t write;
    if (entry.vtable->get_write_stream(entry.data, &write) < 0)
      return -1;
    defer STRONG_UNLOCK(*write.state->lock);
    return __wasilibc_write(&write, buf, nbyte);
  }
#elif defined(__webp2__)
  if (entry.vtable->write) {
    return entry.vtable->write(entry.data, buf, nbyte);
  }
#else
#error "Unknown WASI version"
#endif
  if (entry.vtable->sendto)
    return entry.vtable->sendto(entry.data, buf, nbyte, 0, NULL, 0);
  errno = EOPNOTSUPP;
  return -1;
}
#endif
