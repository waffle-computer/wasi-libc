// epoll_pwait and epoll_pwait2, which wait under a temporary signal mask.
//
// Their own archive member, because they link main's exit mask
// (wasi/waffle_exit_mask.h), which epoll_wait must not.
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/epoll.h>
#include <time.h>
#include <wasi/waffle_epoll.h>
#include <wasi/waffle_exit_mask.h>
#include <wasi/waffle_reserved_signals.h>

#define NSEC_PER_SEC 1000000000LL

WAFFLE_LINK_EXIT_MASK(__waffle_epoll_block_exit_link);

static int wait_under_mask(int epfd, struct epoll_event *events, int maxevents,
                           int64_t timeout_ns, const sigset_t *sigmask) {
  if (sigmask == NULL)
    return __waffle_epoll_point(epfd, events, maxevents, timeout_ns, NULL);
  uint64_t bits = __waffle_application_sigset(sigmask);
  return __waffle_epoll_point(epfd, events, maxevents, timeout_ns, &bits);
}

int epoll_pwait2(int epfd, struct epoll_event *events, int maxevents,
                 const struct timespec *timeout, const sigset_t *sigmask) {
  int64_t timeout_ns = -1;
  if (timeout != NULL) {
    if (timeout->tv_sec < 0 || timeout->tv_nsec < 0 ||
        timeout->tv_nsec >= NSEC_PER_SEC) {
      errno = EINVAL;
      return -1;
    }
    int64_t sec = (int64_t)timeout->tv_sec;
    int64_t nsec = (int64_t)timeout->tv_nsec;
    if (sec > (INT64_MAX - nsec) / NSEC_PER_SEC) {
      timeout_ns = INT64_MAX;
    } else {
      timeout_ns = sec * NSEC_PER_SEC + nsec;
    }
  }
  return wait_under_mask(epfd, events, maxevents, timeout_ns, sigmask);
}

int epoll_pwait(int epfd, struct epoll_event *events, int maxevents, int timeout,
                const sigset_t *sigmask) {
  return wait_under_mask(epfd, events, maxevents,
                         __waffle_epoll_timeout_ns(timeout), sigmask);
}
