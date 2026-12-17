#ifndef __wasi_waffle_poll_h
#define __wasi_waffle_poll_h

// The waits behind poll, ppoll, select and pselect. ppoll and pselect name the
// profile's masked wait; poll and select pass a null mask, so a program that
// calls only those never imports runtime_proc.ppoll.

#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/select.h>
#include <time.h>
#include <wasi/version.h>

#ifdef __wasip1__
#include <wasi/waffle_posix.h>
#include <wasi/waffle_reserved_signals.h>
#endif

struct __waffle_poll_mask;

__attribute__((__visibility__("hidden"))) int
__waffle_poll_point(struct pollfd *fds, nfds_t nfds,
                    const struct timespec *timeout,
                    const struct __waffle_poll_mask *mask);
__attribute__((__visibility__("hidden"))) int
__waffle_select_point(int nfds, fd_set *restrict readfds,
                      fd_set *restrict writefds, fd_set *restrict errorfds,
                      const struct timespec *restrict timeout,
                      const struct __waffle_poll_mask *mask);

// A wait's temporary signal mask, without libc's reserved signals, and the
// profile call that waits under it.
struct __waffle_poll_mask {
#ifdef __wasip1__
  __typeof__(__waffle_ppoll_hook) *wait;
#endif
  uint64_t bits;
};

// The mask to wait under, or null for none. Without the profile the host
// delivers no signals, so a mask changes nothing and is ignored.
static inline const struct __waffle_poll_mask *
__waffle_poll_mask_from(struct __waffle_poll_mask *mask, const sigset_t *set) {
#ifdef __wasip1__
  if (set != NULL && __waffle_ppoll_hook) {
    mask->wait = __waffle_ppoll_hook;
    mask->bits = __waffle_application_sigset(set);
    return mask;
  }
#else
  (void)mask;
  (void)set;
#endif
  return NULL;
}

#endif
