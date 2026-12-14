// Copyright (c) 2015-2016 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <common/clock.h>
#include <common/time.h>
#include <assert.h>
#include <wasi/api.h>
#include <errno.h>
#include <time.h>
#include <wasi/wasip3_block.h>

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

int clock_nanosleep(clockid_t clock_id, int flags, const struct timespec *rqtp,
                    struct timespec *rmtp) {
  if ((flags & ~TIMER_ABSTIME) != 0)
    return EINVAL;
  if (rqtp == NULL)
    return EFAULT;

#if defined(__wasip1__)
  if (clock_id == NULL)
    return EINVAL;
  if (__waffle_clock_nanosleep_hook) {
    int result = __waffle_clock_nanosleep_hook((int32_t)clock_id->id, flags,
                                              rqtp, rmtp);
    if (result != ENOSYS)
      return result;
  }
  // Prepare polling subscription.
  __wasi_subscription_t sub = {
      .u.tag = __WASI_EVENTTYPE_CLOCK,
      .u.u.clock.id = clock_id->id,
      .u.u.clock.flags = flags,
  };
  if (!timespec_to_timestamp_clamp(rqtp, &sub.u.u.clock.timeout))
    return EINVAL;

  // Block until polling event is triggered.
  size_t nevents;
  __wasi_event_t ev;
  __wasi_errno_t error = __wasi_poll_oneoff(&sub, &ev, 1, &nevents);
  return error == 0 && ev.error == 0 ? 0 : ENOTSUP;
#elif defined(__wasip2__) || defined(__wasip3__)

  if (clock_id != CLOCK_MONOTONIC) {
    // wasip{2,3} only provide a pollable for monotonic clocks
    return ENOTSUP;
  }

  int64_t duration = (rqtp->tv_sec * NSEC_PER_SEC) + rqtp->tv_nsec;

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
#else // defined(__wasip3__)
  if (flags & TIMER_ABSTIME) {
    __wasilibc_subtask_await(monotonic_clock_wait_until(duration));
  } else {
    __wasilibc_subtask_await(monotonic_clock_wait_for(duration));
  }
#endif
  return 0;

#else
# error "Unsupported WASI version"
#endif
}

weak_alias(clock_nanosleep, __clock_nanosleep);
