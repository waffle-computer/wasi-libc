// Copyright (c) 2015 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <wasi/libc.h>
#include <wasi/libc-nocwd.h>
#include <dirent.h>
#include <fcntl.h>
#include <stddef.h>
#include <unistd.h>
#include <wasi/waffle_cancel.h>

DIR *__wasilibc_nocwd_opendirat(int dir, const char *dirname) {
  // Open directory.
  int fd = __wasilibc_nocwd_openat_nomode(
      dir, dirname, O_RDONLY | O_NONBLOCK | O_DIRECTORY | O_CLOEXEC);
  if (fd == -1)
    return NULL;

  // Create directory handle.
  DIR *result = fdopendir(fd);
  if (result == NULL)
    __close_nocancel(fd);
  return result;
}
