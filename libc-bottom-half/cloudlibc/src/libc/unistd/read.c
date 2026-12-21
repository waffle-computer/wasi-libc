// Copyright (c) 2015-2016 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <wasi/api.h>
#include <errno.h>
#include <unistd.h>
#include <wasi/waffle_cancel.h>
#if defined(__wasip1__)
#include <wasi/waffle_continuation_arena.h>
#endif

#if !defined(__wasip1__)
#include <stddefer.h>
#include <wasi/descriptor_table.h>
#include <wasi/file_utils.h>
#include <common/errors.h>
#include <string.h>
#include "lock.h"
#endif

// read without its cancellation point, for libc's own reads.
ssize_t __read_nocancel(int fildes, void *buf, size_t nbyte) {
#if defined(__wasip1__)
  __wasi_iovec_t iov = {.buf = buf, .buf_len = nbyte};
  size_t bytes_read;
  __wasi_errno_t error;
  if (__waffle_sleep_read_hook) {
    error = __waffle_sleep_read_hook(fildes, &iov, 1, &bytes_read);
  } else {
    error = WAFFLE_CANCEL_WINDOW(
        __WASI_ERRNO_INTR, __imported_wasi_snapshot_preview1_fd_read(
                               fildes, (int32_t)&iov, 1, (int32_t)&bytes_read));
  }
  if (error != 0) {
    errno = error == ENOTCAPABLE ? EBADF : error;
    return -1;
  }
  return bytes_read;
#else
  descriptor_table_entry_t entry;
  if (descriptor_table_get(fildes, &entry) < 0)
    return -1;
  defer descriptor_table_entry_dec(entry);
#if defined(__wasip2__) || defined(__wasip3__)
  if (entry.vtable->get_read_stream) {
    wasi_read_t read;
    if (entry.vtable->get_read_stream(entry.data, &read) < 0)
      return -1;
    defer STRONG_UNLOCK(*read.state->lock);
    return __wasilibc_read(&read, buf, nbyte);
  }
#elif defined(__webp2__)
  if (entry.vtable->read) {
    return entry.vtable->read(entry.data, buf, nbyte);
  }
#else
#error "Unknown WASI version"
#endif
  if (entry.vtable->recvfrom)
    return entry.vtable->recvfrom(entry.data, buf, nbyte, 0, NULL, NULL);
  errno = EOPNOTSUPP;
  return -1;
#endif
}

ssize_t read(int fildes, void *buf, size_t nbyte) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      __read_nocancel(fildes, buf, nbyte));
}
