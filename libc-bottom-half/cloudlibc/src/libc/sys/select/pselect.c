// Copyright (c) 2015-2016 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <common/time.h>
#include <sys/select.h>
#include <wasi/api.h>
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_poll.h>

// Waffle: the sets together can name 3 * FD_SETSIZE descriptors, and a thread
// may have a stack of 64 KiB, so only a short list is on it.
#define STACK_ENTRIES 8

#ifdef __wasip1__
#include <wasi/waffle_posix.h>

// The exception set is merged last, so only entries at the end can have
// POLLPRI alone. WASI has no urgent data. Validate those fds, but leave them
// out of ppoll: a persistent HUP or ERR cannot satisfy Linux's POLLEX_SET.
static int remove_exception_only(const struct pollfd *fds, size_t *count) {
  while (*count && fds[*count - 1].events == POLLPRI) {
    __wasi_fdstat_t stat;
    __wasi_errno_t error = __wasi_fd_fdstat_get(fds[*count - 1].fd, &stat);
    if (error != 0) {
      errno = error;
      return -1;
    }
    *count -= 1;
  }
  return 0;
}
#endif

// poll_fds has room for every descriptor of the three sets.
static int select_with_list(int nfds, fd_set *restrict readfds,
                            fd_set *restrict writefds,
                            fd_set *restrict errorfds,
                            const struct timespec *restrict timeout,
                            const struct __waffle_poll_mask *mask,
                            struct pollfd *poll_fds) {
  size_t poll_nfds = 0;

  // Combine the event bits when the same file descriptor appears in more than
  // one set.
  struct {
    const fd_set *set;
    short events;
  } sets[3] = {
      {readfds, POLLRDNORM},
      {writefds, POLLWRNORM},
      {errorfds, POLLPRI},
  };
  for (size_t s = 0; s < 3; s++) {
    for (size_t i = 0; i < sets[s].set->__nfds; i++) {
      int fd = sets[s].set->__fds[i];
      if (fd >= nfds)
        continue;
      size_t j = 0;
      while (j < poll_nfds && poll_fds[j].fd != fd)
        ++j;
      if (j == poll_nfds) {
        poll_fds[poll_nfds++] = (struct pollfd){
            .fd = fd,
            .events = 0,
            .revents = 0,
        };
      }
      poll_fds[j].events |= sets[s].events;
    }
  }

#ifdef __wasip1__
  if (__waffle_select_pause_hook) {
    if (remove_exception_only(poll_fds, &poll_nfds) < 0)
      return -1;
    // An empty poll_oneoff cannot block. Keep a NULL timeout interruptible
    // without importing signal operations into stock Preview 1 programs. A
    // masked wait for signals alone stays with ppoll's hook.
    if (poll_nfds == 0 && timeout == NULL && mask == NULL)
      return __waffle_select_pause_hook();
  }
#endif

  if (__waffle_poll_point(poll_fds, poll_nfds, timeout, mask) < 0) {
    return -1;
  }

  // POSIX requires select/pselect to fail with EBADF if any of the file
  // descriptors is not a valid open descriptor. poll() reports these with
  // POLLNVAL, so surface that as EBADF here rather than silently dropping the
  // descriptor from the result sets.
  for (size_t i = 0; i < poll_nfds; ++i) {
    if ((poll_fds[i].revents & POLLNVAL) != 0) {
      errno = EBADF;
      return -1;
    }
  }

  // Waffle: as Linux's select does (POLLIN_SET and POLLOUT_SET in
  // fs/select.c), a descriptor asked about for reading is readable on a
  // hangup or an error, and one asked about for writing is writable on an
  // error. A pipe or terminal at end of file, which poll reports as POLLHUP
  // without POLLIN, still wakes its reader.
  FD_ZERO(readfds);
  FD_ZERO(writefds);
  FD_ZERO(errorfds);
  for (size_t i = 0; i < poll_nfds; ++i) {
    struct pollfd* pollfd = poll_fds + i;
    short readable =
        (pollfd->events & POLLRDNORM) != 0 ? POLLRDNORM | POLLHUP | POLLERR : 0;
    short writable =
        (pollfd->events & POLLWRNORM) != 0 ? POLLWRNORM | POLLERR : 0;
    if ((pollfd->revents & readable) != 0) {
      readfds->__fds[readfds->__nfds++] = pollfd->fd;
    }
    if ((pollfd->revents & writable) != 0) {
      writefds->__fds[writefds->__nfds++] = pollfd->fd;
    }
    if ((pollfd->revents & POLLPRI) != 0) {
      errorfds->__fds[errorfds->__nfds++] = pollfd->fd;
    }
  }

  return readfds->__nfds + writefds->__nfds + errorfds->__nfds;
}

static int select_checked(int nfds, fd_set *restrict readfds,
                          fd_set *restrict writefds, fd_set *restrict errorfds,
                          const struct timespec *restrict timeout,
                          const struct __waffle_poll_mask *mask) {
  // Negative file descriptor upperbound.
  if (nfds < 0) {
    errno = EINVAL;
    return -1;
  }

  // Replace NULL pointers by the empty set.
  fd_set empty;
  FD_ZERO(&empty);
  if (readfds == NULL)
    readfds = &empty;
  if (writefds == NULL)
    writefds = &empty;
  if (errorfds == NULL)
    errorfds = &empty;

  // malloc is safe here for the same reason as in ppoll.
  struct pollfd few[STACK_ENTRIES];
  struct pollfd *poll_fds = few;
  size_t count = readfds->__nfds + writefds->__nfds + errorfds->__nfds;
  if (count > STACK_ENTRIES) {
    poll_fds = malloc(count * sizeof(*poll_fds));
    if (poll_fds == NULL) {
      errno = ENOMEM;
      return -1;
    }
  }
  int ready = select_with_list(nfds, readfds, writefds, errorfds, timeout, mask,
                               poll_fds);
  if (poll_fds != few) {
    int saved = errno;
    free(poll_fds);
    errno = saved;
  }
  return ready;
}

// The wait inside is a point of its own. This one is around it, so that a
// cancel acts only after the list is freed.
int __waffle_select_point(int nfds, fd_set *restrict readfds,
                          fd_set *restrict writefds, fd_set *restrict errorfds,
                          const struct timespec *restrict timeout,
                          const struct __waffle_poll_mask *mask) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(
      outer, select_checked(nfds, readfds, writefds, errorfds, timeout, mask));
}
