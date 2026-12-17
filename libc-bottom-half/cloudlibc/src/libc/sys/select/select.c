// Copyright (c) 2015 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <common/limits.h>
#include <common/time.h>
#include <sys/select.h>

#include <errno.h>
#include <stddef.h>
#include <wasi/waffle_poll.h>

int select(int nfds, fd_set *restrict readfds, fd_set *restrict writefds,
           fd_set *restrict errorfds, struct timeval *restrict timeout) {
  if (timeout != NULL) {
    // Timeout specified.
    if (timeout->tv_sec < 0 || timeout->tv_usec < 0) {
      errno = EINVAL;
      return -1;
    }
    // Whole seconds in tv_usec carry into tv_sec, as in Linux.
    struct timespec ts = {
        .tv_nsec = (long)(timeout->tv_usec % USEC_PER_SEC) * NSEC_PER_USEC};
    if (__builtin_add_overflow(timeout->tv_sec, timeout->tv_usec / USEC_PER_SEC,
                               &ts.tv_sec)) {
      ts.tv_sec = NUMERIC_MAX(time_t);
      ts.tv_nsec = NSEC_PER_SEC - 1;
    }
    return __waffle_select_point(nfds, readfds, writefds, errorfds, &ts, NULL);
  } else {
    // No timeout specified.
    return __waffle_select_point(nfds, readfds, writefds, errorfds, NULL, NULL);
  }
}
