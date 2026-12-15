// Waffle's Linux timerfd(2) wrappers over runtime_proc.timerfd_*.
// Compiled with -ffunction-sections into libc.a so guests that never call
// timerfd_* pull zero runtime_proc timerfd imports.
#define _GNU_SOURCE
#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-timerfd.c is only built for WASI preview 1"
#endif
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/timerfd.h>
#include <time.h>
#include <wasi/waffle_posix.h>

#define RUNTIME_PROC(name)                                                     \
  __attribute__((import_module("runtime_proc"), import_name(name)))

#define WAFFLE_TFD_CLOEXEC 1
#define WAFFLE_TFD_NONBLOCK 2
#define WAFFLE_TFD_TIMER_ABSTIME 1
#define WAFFLE_TFD_TIMER_CANCEL_ON_SET 2

RUNTIME_PROC("timerfd_create") extern int32_t
__waffle_rp_timerfd_create(int32_t clockid, int32_t flags);
RUNTIME_PROC("timerfd_settime") extern int32_t
__waffle_rp_timerfd_settime(int32_t fd, int32_t flags,
                            const struct __waffle_raw_itimerspec *new_val,
                            struct __waffle_raw_itimerspec *old_val);
RUNTIME_PROC("timerfd_gettime") extern int32_t
__waffle_rp_timerfd_gettime(int32_t fd, struct __waffle_raw_itimerspec *curr);

int timerfd_create(clockid_t clockid, int flags) {
  int32_t raw_clock = 0;
  if (__waffle_decode_clock_id(clockid, &raw_clock) < 0) return -1;
  if ((flags & ~(TFD_CLOEXEC | TFD_NONBLOCK)) != 0) {
    errno = EINVAL;
    return -1;
  }
  int32_t wire_flags = 0;
  if ((flags & TFD_CLOEXEC) != 0) wire_flags |= WAFFLE_TFD_CLOEXEC;
  if ((flags & TFD_NONBLOCK) != 0) wire_flags |= WAFFLE_TFD_NONBLOCK;
  int32_t rc = __waffle_rp_timerfd_create(raw_clock, wire_flags);
  if (rc < 0) {
    errno = -rc;
    return -1;
  }
  return (int)rc;
}

int timerfd_settime(int fd, int flags, const struct itimerspec *new_value,
                    struct itimerspec *old_value) {
  if (new_value == NULL) {
    errno = EFAULT;
    return -1;
  }
  if ((flags & ~(TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET)) != 0) {
    errno = EINVAL;
    return -1;
  }
  int32_t wire_flags = 0;
  if ((flags & TFD_TIMER_ABSTIME) != 0) wire_flags |= WAFFLE_TFD_TIMER_ABSTIME;
  if ((flags & TFD_TIMER_CANCEL_ON_SET) != 0) {
    wire_flags |= WAFFLE_TFD_TIMER_CANCEL_ON_SET;
  }
  struct __waffle_raw_itimerspec raw_new;
  struct __waffle_raw_itimerspec raw_old;
  __waffle_pack_itimerspec(new_value, &raw_new);
  int32_t rc = __waffle_rp_timerfd_settime(fd, wire_flags, &raw_new,
                                           old_value ? &raw_old : NULL);
  if (rc < 0) {
    errno = -rc;
    return -1;
  }
  if (old_value != NULL) __waffle_unpack_itimerspec(&raw_old, old_value);
  return 0;
}

int timerfd_gettime(int fd, struct itimerspec *curr_value) {
  if (curr_value == NULL) {
    errno = EFAULT;
    return -1;
  }
  struct __waffle_raw_itimerspec raw;
  int32_t rc = __waffle_rp_timerfd_gettime(fd, &raw);
  if (rc < 0) {
    errno = -rc;
    return -1;
  }
  __waffle_unpack_itimerspec(&raw, curr_value);
  return 0;
}
