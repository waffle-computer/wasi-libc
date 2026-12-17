// Waffle's Linux epoll(7) wrappers over runtime_proc.epoll_*.
// Compiled with -ffunction-sections into libc.a so guests that never call
// epoll_* pull zero runtime_proc epoll imports.
#define _GNU_SOURCE
#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-epoll.c is only built for WASI preview 1"
#endif
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/epoll.h>
#include <time.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_fork.h>
#include <wasi/waffle_posix.h>

#define RUNTIME_PROC(name)                                                     \
  __attribute__((import_module("runtime_proc"), import_name(name)))

#define WAFFLE_EPOLL_CLOEXEC 1
#define NSEC_PER_SEC 1000000000LL
#define NSEC_PER_MSEC 1000000LL

_Static_assert(sizeof(struct epoll_event) == 16,
               "struct epoll_event must be 16 bytes on wasm32");
_Static_assert(offsetof(struct epoll_event, events) == 0,
               "epoll_event.events must be at offset 0");
_Static_assert(offsetof(struct epoll_event, data) == 8,
               "epoll_event.data must be at offset 8");
_Static_assert(EPOLLRDHUP == 0x2000, "EPOLLRDHUP must be 0x2000");
_Static_assert(POLLRDHUP == 0x0400, "POLLRDHUP must be 0x0400");

RUNTIME_PROC("epoll_create1") extern int32_t
__waffle_rp_epoll_create1(int32_t flags);
RUNTIME_PROC("epoll_ctl") extern int32_t
__waffle_rp_epoll_ctl(int32_t epfd, int32_t op, int32_t fd,
                      const struct epoll_event *event);
RUNTIME_PROC("epoll_pwait") extern int32_t
__waffle_rp_epoll_pwait(int32_t epfd, struct epoll_event *events,
                        int32_t maxevents, int64_t timeout_ns,
                        const uint64_t *sigmask, int32_t *out_count);

static int32_t check_fork_landing(int32_t rc) {
  if (rc > 0 && __waffle_fork_longjmp) __waffle_fork_longjmp();
  return rc;
}

// The cancellation point of epoll_wait, epoll_pwait and epoll_pwait2.
static int run_epoll_pwait(int epfd, struct epoll_event *events, int maxevents,
                           int64_t timeout_ns, const sigset_t *sigmask) {
  uint64_t wire_mask = 0;
  const uint64_t *mask_ptr = NULL;
  if (sigmask != NULL) {
    wire_mask = __waffle_pack_sigset(sigmask);
    mask_ptr = &wire_mask;
  }
  int32_t out_count = 0;
  int outer = __waffle_cancel_point_enter();
  int32_t rc = WAFFLE_CANCEL_WINDOW(
      -EINTR, __waffle_rp_epoll_pwait(epfd, events, maxevents, timeout_ns,
                                      mask_ptr, &out_count));
  rc = check_fork_landing(rc);
  if (rc != 0) {
    errno = rc < 0 ? -rc : ENOSYS;
    return __waffle_cancel_point_finish(outer, -1);
  }
  return __waffle_cancel_point_finish(outer, out_count);
}

int epoll_create1(int flags) {
  if ((flags & ~EPOLL_CLOEXEC) != 0) {
    errno = EINVAL;
    return -1;
  }
  int32_t wire_flags = (flags & EPOLL_CLOEXEC) != 0 ? WAFFLE_EPOLL_CLOEXEC : 0;
  int32_t rc = __waffle_rp_epoll_create1(wire_flags);
  if (rc < 0) {
    errno = -rc;
    return -1;
  }
  return (int)rc;
}

int epoll_create(int size) {
  if (size <= 0) {
    errno = EINVAL;
    return -1;
  }
  return epoll_create1(0);
}

int epoll_ctl(int epfd, int op, int fd, struct epoll_event *event) {
  if (op != EPOLL_CTL_DEL && event == NULL) {
    errno = EFAULT;
    return -1;
  }
  int32_t rc = __waffle_rp_epoll_ctl(epfd, op, fd, event);
  if (rc < 0) {
    errno = -rc;
    return -1;
  }
  return 0;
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
  return run_epoll_pwait(epfd, events, maxevents, timeout_ns, sigmask);
}

int epoll_pwait(int epfd, struct epoll_event *events, int maxevents, int timeout,
                const sigset_t *sigmask) {
  int64_t timeout_ns = timeout < 0 ? -1LL : (int64_t)timeout * NSEC_PER_MSEC;
  return run_epoll_pwait(epfd, events, maxevents, timeout_ns, sigmask);
}

int epoll_wait(int epfd, struct epoll_event *events, int maxevents,
               int timeout) {
  return epoll_pwait(epfd, events, maxevents, timeout, NULL);
}
