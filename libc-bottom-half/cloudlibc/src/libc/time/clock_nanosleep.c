// Copyright (c) 2015-2016 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <assert.h>
#include <common/clock.h>
#include <common/time.h>
#include <errno.h>
#include <time.h>
#include <wasi/api.h>
#include <wasi/report-error.h>
#include <wasi/waffle_cancel.h>
#include <wasi/wasip3_block.h>

#ifndef __wasip1__
#include <stddefer.h>
#endif

#ifdef __wasip1__
static_assert(TIMER_ABSTIME == __WASI_SUBCLOCKFLAGS_SUBSCRIPTION_CLOCK_ABSTIME,
              "Value mismatch");
// Waffle's waffle-process.o supplies the strong interruptible sleep hook over
// runtime_proc.clock_nanosleep. Stock WASI links keep this weak symbol NULL
// and fall back to __wasi_poll_oneoff with zero runtime_proc imports.
__attribute__((__weak__)) extern int __waffle_clock_nanosleep_hook(
    int32_t clock_id, int flags, const struct timespec *rqtp,
    struct timespec *rmtp);
#endif

static int sleep_point(clockid_t clock_id, int flags,
                       const struct timespec *rqtp, struct timespec *rmtp) {
  if ((flags & ~TIMER_ABSTIME) != 0)
    return EINVAL;
  if (rqtp == NULL)
    return EFAULT;
  if (rqtp->tv_nsec >= 1000000000L || rqtp->tv_nsec < 0 || rqtp->tv_sec < 0)
    return EINVAL;

#if defined(__wasip1__)
  // As on Linux: a thread that sleeps uses no time, so it would never wake.
  if (clock_id == NULL || clock_id->id == CLOCKID_THREAD_CPUTIME_ID)
    return EINVAL;
  if (clock_id->id == CLOCKID_REALTIME_ALARM ||
      clock_id->id == CLOCKID_BOOTTIME_ALARM)
    return ENOTSUP;
  int32_t sleep_clock =
      clock_id->id == CLOCKID_BOOTTIME ? (int32_t)__WASI_CLOCKID_MONOTONIC
                                       : (int32_t)clock_id->id;
  if (__waffle_clock_nanosleep_hook) {
    int result = __waffle_clock_nanosleep_hook(sleep_clock, flags, rqtp, rmtp);
    if (result != ENOSYS)
      return result;
  }
  // A WASI host may take this clock for the wall clock.
  if (sleep_clock == CLOCKID_PROCESS_CPUTIME_ID)
    return ENOTSUP;
  // Prepare polling subscription.
  __wasi_subscription_t sub = {
      .u.tag = __WASI_EVENTTYPE_CLOCK,
      .u.u.clock.id = (__wasi_clockid_t)sleep_clock,
      .u.u.clock.flags = flags,
  };
  if (!timespec_to_timestamp_clamp(rqtp, &sub.u.u.clock.timeout))
    return EINVAL;

  // Block until polling event is triggered.
  size_t nevents;
  __wasi_event_t ev;
  __wasi_errno_t error = WAFFLE_CANCEL_WINDOW(
      __WASI_ERRNO_INTR,
      __imported_wasi_snapshot_preview1_poll_oneoff(
          (int32_t)&sub, (int32_t)&ev, 1, (int32_t)&nevents));
  if (error == __WASI_ERRNO_INTR)
    return EINTR;
  return error == 0 && ev.error == 0 ? 0 : ENOTSUP;
#elif defined(__wasip2__) || defined(__wasip3__) || defined(__webp2__)

  // WASIp{2,3} only provide methods of blocking on a monotonic clock, so fudge
  // things a bit here. Relative sleeps on other clocks become sleeps on the
  // monotonic clock which in theory should be close enough. Absolute sleeps
  // require getting the current time on the requested clock, converting it to
  // a relative duration, and then sleeping that relative amount on the
  // monotonic clock.
  //
  // This isn't 100% accurate but it's the best that can be done with the
  // APIs on WASIp{2,3} it seems.
  const struct timespec *at = rqtp;
  struct timespec rel;
  if (clock_id->id != CLOCKID_MONOTONIC && (flags & TIMER_ABSTIME)) {
    int prev_errno = errno;
    defer errno = prev_errno;
    if (__clock_gettime(clock_id, &rel) != 0)
      return errno;
    rel.tv_sec = at->tv_sec - rel.tv_sec;
    if ((rel.tv_nsec = at->tv_nsec - rel.tv_nsec) < 0) {
      rel.tv_sec--;
      rel.tv_nsec += 1000000000;
    }
    // If the absolute time was in the past, then clamp to a 0-duration sleep.
    if (rel.tv_sec < 0) {
      rel.tv_sec = 0;
      rel.tv_nsec = 0;
    }
    at = &rel;
    flags &= ~TIMER_ABSTIME;
  }

  uint64_t duration;
  if (__builtin_mul_overflow((uint64_t)at->tv_sec, NSEC_PER_SEC, &duration) ||
      __builtin_add_overflow(duration, (uint64_t)at->tv_nsec, &duration))
    duration = UINT64_MAX;

#ifdef __wasip2__
  // Prepare pollable
  monotonic_clock_own_pollable_t pollable;
  if (flags & TIMER_ABSTIME) {
    pollable = monotonic_clock_subscribe_instant(duration);
  } else {
    pollable = monotonic_clock_subscribe_duration(duration);
  }

  // Block until polling event is triggered.
  poll_method_pollable_block(poll_borrow_pollable(pollable));

  poll_pollable_drop_own(pollable);
#elif defined(__wasip3__)
  if (flags & TIMER_ABSTIME) {
    __wasilibc_subtask_await(monotonic_clock_wait_until(duration));
  } else {
    __wasilibc_subtask_await(monotonic_clock_wait_for(duration));
  }
#else // defined(__webp2__)
  // Allow zero-length sleeps but otherwise return an error.
  if (duration != 0) {
    WASILIBC_LOG_UNSUPPORTED("clock_nanosleep");
    return ENOSYS;
  }
#endif
  return 0;
#else
# error "Unsupported WASI version"
#endif
}

int clock_nanosleep(clockid_t clock_id, int flags, const struct timespec *rqtp,
                    struct timespec *rmtp) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_leave(
      outer, sleep_point(clock_id, flags, rqtp, rmtp));
}

weak_alias(clock_nanosleep, __clock_nanosleep);
