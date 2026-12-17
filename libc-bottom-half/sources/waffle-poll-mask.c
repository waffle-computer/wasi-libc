// ppoll and pselect, which wait under a temporary signal mask.
//
// Their own archive member, because they link main's exit mask
// (wasi/waffle_exit_mask.h), which poll and select must not.
#define _GNU_SOURCE
#include <poll.h>
#include <stddef.h>
#include <sys/select.h>
#include <wasi/waffle_poll.h>

// The mask to wait under, or null for none. Without the profile the host
// delivers no signals, so a mask changes nothing and is ignored.
static const struct __waffle_poll_mask *
poll_mask_from(struct __waffle_poll_mask *mask, const sigset_t *set) {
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

int ppoll(struct pollfd *fds, nfds_t nfds, const struct timespec *timeout,
          const sigset_t *sigmask) {
  struct __waffle_poll_mask mask;
  return __waffle_poll_point(fds, nfds, timeout,
                             poll_mask_from(&mask, sigmask));
}

int pselect(int nfds, fd_set *restrict readfds, fd_set *restrict writefds,
            fd_set *restrict errorfds, const struct timespec *restrict timeout,
            const sigset_t *sigmask) {
  struct __waffle_poll_mask mask;
  return __waffle_select_point(nfds, readfds, writefds, errorfds, timeout,
                               poll_mask_from(&mask, sigmask));
}

#if defined(__wasip1__) && defined(__wasm_atomics__)
// pthread_exit finds this only in a program that calls ppoll or pselect.
__attribute__((__visibility__("hidden"))) void __waffle_poll_block_exit(void) {
  if (__waffle_block_exit_hook) __waffle_block_exit_hook();
}
#endif
