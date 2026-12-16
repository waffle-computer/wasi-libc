// Copyright (c) 2015-2016 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <_/cdefs.h>
#include <errno.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <wasi/api.h>
#include <wasi/descriptor_table.h>

#if defined(__wasip1__)
#include <fcntl.h>
#include <stdint.h>
#include <wasi/waffle_tty.h>

static int waffle_tty_ioctl(int fd, uint32_t req, uint32_t arg) {
  if (!__waffle_tty_ioctl_hook) {
    errno = ENOTTY;
    return -1;
  }
  int32_t res = __waffle_tty_ioctl_hook(fd, req, arg);
  if (res < 0) {
    errno = -res;
    return -1;
  }
  return res;
}

static int waffle_translate_peer_flags(int oflags, uint32_t *out) {
  const int allowed = O_RDONLY | O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC;
  if ((oflags & ~allowed) != 0) {
    errno = EINVAL;
    return -1;
  }
  int acc = oflags & (O_RDONLY | O_WRONLY);
  if (acc == 0) {
    errno = EINVAL;
    return -1;
  }
  uint32_t flags = 0;
  if ((oflags & O_CLOEXEC) != 0)
    flags |= __WAFFLE_TTY_OPEN_CLOEXEC;
  if ((oflags & O_NONBLOCK) != 0)
    flags |= __WAFFLE_TTY_OPEN_NONBLOCK;
  if ((oflags & O_NOCTTY) != 0)
    flags |= __WAFFLE_TTY_OPEN_NOCTTY;
  if (acc == O_RDONLY)
    flags |= __WAFFLE_TTY_OPEN_RDONLY;
  else if (acc == O_WRONLY)
    flags |= __WAFFLE_TTY_OPEN_WRONLY;
  *out = flags;
  return 0;
}
#else
#include <stddefer.h>
#endif

int ioctl(int fildes, int request, ...) {
  switch ((unsigned int)request) {
    case FIONREAD:
#if defined(__wasip1__)
    case TIOCINQ: {
      va_list ap;
      va_start(ap, request);
      int *result = va_arg(ap, int *);
      va_end(ap);
      if (!result) {
        errno = EFAULT;
        return -1;
      }
      if (__waffle_tty_ioctl_hook) {
        int32_t tty_res =
            __waffle_tty_ioctl_hook(fildes, TIOCINQ, (uint32_t)(uintptr_t)result);
        if (tty_res == 0)
          return 0;
        if (tty_res != -ENOTTY && tty_res != -ENOSYS) {
          errno = -tty_res;
          return -1;
        }
      }
      // Poll the file descriptor to determine how many bytes can be read.
      __wasi_subscription_t subscriptions[2] = {
          {
              .u.tag = __WASI_EVENTTYPE_FD_READ,
              .u.u.fd_read.file_descriptor = fildes,
          },
          {
              .u.tag = __WASI_EVENTTYPE_CLOCK,
              .u.u.clock.id = __WASI_CLOCKID_MONOTONIC,
          },
      };
      __wasi_event_t events[__arraycount(subscriptions)];
      size_t nevents;
      __wasi_errno_t error = __wasi_poll_oneoff(
          subscriptions, events, __arraycount(subscriptions), &nevents);
      if (error != 0) {
        errno = error;
        return -1;
      }

      // Extract number of bytes for reading from poll results.
      for (size_t i = 0; i < nevents; ++i) {
        __wasi_event_t *event = &events[i];
        if (event->error != 0) {
          errno = event->error;
          return -1;
        }
        if (event->type == __WASI_EVENTTYPE_FD_READ) {
          *result = event->fd_readwrite.nbytes;
          return 0;
        }
      }

      // No data available for reading.
      *result = 0;
      return 0;
    }
#elif defined(__wasip2__) || defined(__wasip3__) || defined(__webp2__)
    {
      // wasip{2,3} and webp2 don't support this operation
      errno = ENOTSUP;
      return -1;
    }
#else
# error "Unknown WASI version"
#endif
    case FIONBIO: {
#if defined(__wasip1__)
      // Obtain the current file descriptor flags.
      __wasi_fdstat_t fds;
      __wasi_errno_t error = __wasi_fd_fdstat_get(fildes, &fds);
      if (error != 0) {
        errno = error;
        return -1;
      }

      // Toggle the non-blocking flag based on the argument.
      va_list ap;
      va_start(ap, request);
      if (*va_arg(ap, const int *) != 0)
        fds.fs_flags |= __WASI_FDFLAGS_NONBLOCK;
      else
        fds.fs_flags &= ~__WASI_FDFLAGS_NONBLOCK;
      va_end(ap);

      // Update the file descriptor flags.
      error = __wasi_fd_fdstat_set_flags(fildes, fds.fs_flags);
      if (error != 0) {
        errno = error;
        return -1;
      }
      return 0;
#elif defined(__wasip2__) || defined(__wasip3__) || defined(__webp2__)
      descriptor_table_entry_t entry;
      if (descriptor_table_get(fildes, &entry) < 0)
        return -1;
      defer descriptor_table_entry_dec(entry);
      va_list ap;
      va_start(ap, request);
      bool blocking = *va_arg(ap, const int *) == 0;
      va_end(ap);

      if (!entry.vtable->set_blocking) {
        errno = EINVAL;
        return -1;
      }
      return entry.vtable->set_blocking(entry.data, blocking);
#else
# error "Unknown WASI version"
#endif
    }
#if defined(__wasip1__)
    case TCGETS:
    case TCSETS:
    case TCSETSW:
    case TCSETSF:
    case TIOCGWINSZ:
    case TIOCSWINSZ:
    case TIOCGPGRP:
    case TIOCSPGRP:
    case TIOCGSID:
    case TIOCGPTN:
    case TIOCSPTLCK:
    case TIOCGPTLCK: {
      va_list ap;
      va_start(ap, request);
      void *ptr = va_arg(ap, void *);
      va_end(ap);
      if (!ptr) {
        errno = EFAULT;
        return -1;
      }
      return waffle_tty_ioctl(fildes, (unsigned int)request,
                              (uint32_t)(uintptr_t)ptr);
    }
    case TIOCSCTTY:
    case TCFLSH:
    case TCSBRK:
    case TCXONC: {
      va_list ap;
      va_start(ap, request);
      int arg = va_arg(ap, int);
      va_end(ap);
      return waffle_tty_ioctl(fildes, (unsigned int)request, (uint32_t)arg);
    }
    case TIOCNOTTY:
      return waffle_tty_ioctl(fildes, (unsigned int)request, 0);
    case TIOCGPTPEER: {
      va_list ap;
      va_start(ap, request);
      int oflags = va_arg(ap, int);
      va_end(ap);
      uint32_t flags = 0;
      if (waffle_translate_peer_flags(oflags, &flags) < 0)
        return -1;
      return waffle_tty_ioctl(fildes, (unsigned int)request, flags);
    }
#endif
    default:
      // Invalid request.
      errno = EINVAL;
      return -1;
  }
}
