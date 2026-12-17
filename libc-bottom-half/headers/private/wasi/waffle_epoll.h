#ifndef __wasi_waffle_epoll_h
#define __wasi_waffle_epoll_h

#include <stdint.h>
#include <sys/epoll.h>

#define WAFFLE_NSEC_PER_MSEC 1000000LL

// The cancellation point of epoll_wait, epoll_pwait and epoll_pwait2, under
// `mask` unless it is null. A negative timeout waits without one.
__attribute__((__visibility__("hidden"))) int
__waffle_epoll_point(int epfd, struct epoll_event *events, int maxevents,
                     int64_t timeout_ns, const uint64_t *mask);

static inline int64_t __waffle_epoll_timeout_ns(int timeout_ms) {
  return timeout_ms < 0 ? -1 : (int64_t)timeout_ms * WAFFLE_NSEC_PER_MSEC;
}

#endif
