// Copyright (c) 2015 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <dirent.h>
#include <unistd.h>
#include <wasi/waffle_cancel.h>

// fdclosedir has freed the stream, so a cancel acting in close would leak the
// descriptor.
int closedir(DIR *dirp) {
  return __close_nocancel(fdclosedir(dirp));
}
