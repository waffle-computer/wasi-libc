// Waffle's POSIX interval and per-process timers over runtime_proc imports.
// Compiled with -ffunction-sections into libc.a so guests that never call
// alarm/getitimer/setitimer/timer_* pull zero runtime_proc timer imports.
#define _GNU_SOURCE
#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-timers.c is only built for WASI preview 1"
#endif
#include <common/clock.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <wasi/waffle_posix.h>

#define RUNTIME_PROC(name)                                                     \
  __attribute__((import_module("runtime_proc"), import_name(name)))

// Internal notify flag passed to runtime_proc.timer_create when sevp == NULL
// so ProcessOwner sets sigev_value.sival_int = timer_id atomically on creation.
#define WAFFLE_TIMER_DEFAULT_SIVAL 0x100

struct waffle_raw_timeval {
  int64_t tv_sec;
  int64_t tv_usec;
};
_Static_assert(sizeof(struct waffle_raw_timeval) == 16,
               "waffle_raw_timeval must be 16 bytes");

struct waffle_raw_itimerval {
  struct waffle_raw_timeval it_interval;
  struct waffle_raw_timeval it_value;
};
_Static_assert(sizeof(struct waffle_raw_itimerval) == 32,
               "waffle_raw_itimerval must be 32 bytes");

_Static_assert(sizeof(union sigval) == 4,
               "wasm32 union sigval must be 4 bytes");

RUNTIME_PROC("itimer_get") extern int32_t
__waffle_rp_itimer_get(int32_t which, struct waffle_raw_itimerval *out);
RUNTIME_PROC("itimer_set") extern int32_t
__waffle_rp_itimer_set(int32_t which,
                       const struct waffle_raw_itimerval *new_val,
                       struct waffle_raw_itimerval *old_val);
RUNTIME_PROC("timer_create") extern int32_t
__waffle_rp_timer_create(int32_t clock_id, int32_t notify, int32_t signo,
                         uint32_t sival_lo, uint32_t sival_hi,
                         int32_t *out_id);
RUNTIME_PROC("timer_settime") extern int32_t
__waffle_rp_timer_settime(int32_t timer_id, int32_t flags,
                          const struct __waffle_raw_itimerspec *new_val,
                          struct __waffle_raw_itimerspec *old_val);
RUNTIME_PROC("timer_gettime") extern int32_t
__waffle_rp_timer_gettime(int32_t timer_id,
                          struct __waffle_raw_itimerspec *out);
RUNTIME_PROC("timer_getoverrun") extern int32_t
__waffle_rp_timer_getoverrun(int32_t timer_id);
RUNTIME_PROC("timer_delete") extern int32_t
__waffle_rp_timer_delete(int32_t timer_id);

static int fail(int32_t rc) {
  errno = -rc;
  return -1;
}

static void pack_itimerval(const struct itimerval *src,
                           struct waffle_raw_itimerval *dst) {
  dst->it_interval.tv_sec = (int64_t)src->it_interval.tv_sec;
  dst->it_interval.tv_usec = (int64_t)src->it_interval.tv_usec;
  dst->it_value.tv_sec = (int64_t)src->it_value.tv_sec;
  dst->it_value.tv_usec = (int64_t)src->it_value.tv_usec;
}

static void unpack_itimerval(const struct waffle_raw_itimerval *src,
                             struct itimerval *dst) {
  dst->it_interval.tv_sec = (time_t)src->it_interval.tv_sec;
  dst->it_interval.tv_usec = (suseconds_t)src->it_interval.tv_usec;
  dst->it_value.tv_sec = (time_t)src->it_value.tv_sec;
  dst->it_value.tv_usec = (suseconds_t)src->it_value.tv_usec;
}

__attribute__((__visibility__("hidden"))) void
__waffle_pack_itimerspec(const struct itimerspec *src,
                         struct __waffle_raw_itimerspec *dst) {
  dst->it_interval.tv_sec = (int64_t)src->it_interval.tv_sec;
  dst->it_interval.tv_nsec = (int32_t)src->it_interval.tv_nsec;
  dst->it_interval._pad = 0;
  dst->it_value.tv_sec = (int64_t)src->it_value.tv_sec;
  dst->it_value.tv_nsec = (int32_t)src->it_value.tv_nsec;
  dst->it_value._pad = 0;
}

__attribute__((__visibility__("hidden"))) void
__waffle_unpack_itimerspec(const struct __waffle_raw_itimerspec *src,
                           struct itimerspec *dst) {
  dst->it_interval.tv_sec = (time_t)src->it_interval.tv_sec;
  dst->it_interval.tv_nsec = (long)src->it_interval.tv_nsec;
  dst->it_value.tv_sec = (time_t)src->it_value.tv_sec;
  dst->it_value.tv_nsec = (long)src->it_value.tv_nsec;
}

__attribute__((__visibility__("hidden"))) int
__waffle_decode_clock_id(clockid_t clock_id, int32_t *out) {
  if (clock_id == CLOCK_REALTIME) {
    *out = CLOCKID_REALTIME;
    return 0;
  }
  if (clock_id == CLOCK_MONOTONIC) {
    *out = CLOCKID_MONOTONIC;
    return 0;
  }
  if (clock_id == CLOCK_BOOTTIME) {
    *out = CLOCKID_BOOTTIME;
    return 0;
  }
  if (clock_id == CLOCK_REALTIME_ALARM) {
    *out = CLOCKID_REALTIME_ALARM;
    return 0;
  }
  if (clock_id == CLOCK_BOOTTIME_ALARM) {
    *out = CLOCKID_BOOTTIME_ALARM;
    return 0;
  }
  errno = EINVAL;
  return -1;
}

static int decode_timer_id(timer_t timerid, int32_t *out) {
  int32_t raw = (int32_t)(intptr_t)timerid;
  if (raw <= 0) {
    errno = EINVAL;
    return -1;
  }
  *out = raw;
  return 0;
}

unsigned alarm(unsigned seconds) {
  struct waffle_raw_itimerval req = {
      .it_interval = {0, 0},
      .it_value = {(int64_t)seconds, 0},
  };
  struct waffle_raw_itimerval old = {
      .it_interval = {0, 0},
      .it_value = {0, 0},
  };
  int32_t rc = __waffle_rp_itimer_set(ITIMER_REAL, &req, &old);
  if (rc < 0) return 0;
  if (old.it_value.tv_sec < 0) return 0;
  uint64_t secs = (uint64_t)old.it_value.tv_sec;
  int64_t usecs = old.it_value.tv_usec;
  if ((secs == 0 && usecs > 0) || usecs >= 500000) secs++;
  if (secs > UINT_MAX) return UINT_MAX;
  return (unsigned)secs;
}

int getitimer(int which, struct itimerval *curr) {
  if (curr == NULL) {
    errno = EFAULT;
    return -1;
  }
  struct waffle_raw_itimerval raw;
  int32_t rc = __waffle_rp_itimer_get(which, &raw);
  if (rc < 0) return fail(rc);
  unpack_itimerval(&raw, curr);
  return 0;
}

int setitimer(int which, const struct itimerval *__restrict new_val,
              struct itimerval *__restrict old_val) {
  if (new_val == NULL) {
    errno = EFAULT;
    return -1;
  }
  struct waffle_raw_itimerval raw_new;
  struct waffle_raw_itimerval raw_old;
  pack_itimerval(new_val, &raw_new);
  int32_t rc =
      __waffle_rp_itimer_set(which, &raw_new, old_val ? &raw_old : NULL);
  if (rc < 0) return fail(rc);
  if (old_val != NULL) unpack_itimerval(&raw_old, old_val);
  return 0;
}

static int decode_sigevent(const struct sigevent *sevp, int32_t *notify,
                           int32_t *signo, uint32_t *sival_lo,
                           uint32_t *sival_hi) {
  if (sevp == NULL) {
    *notify = SIGEV_SIGNAL | WAFFLE_TIMER_DEFAULT_SIVAL;
    *signo = SIGALRM;
    *sival_lo = 0;
    *sival_hi = 0;
    return 0;
  }
  switch (sevp->sigev_notify) {
  case SIGEV_NONE:
    *notify = SIGEV_NONE;
    *signo = 0;
    *sival_lo = 0;
    *sival_hi = 0;
    return 0;
  case SIGEV_SIGNAL:
    *notify = SIGEV_SIGNAL;
    *signo = sevp->sigev_signo;
    *sival_lo = (uint32_t)sevp->sigev_value.sival_int;
    *sival_hi = 0;
    return 0;
  case SIGEV_THREAD:
  case SIGEV_THREAD_ID:
    errno = ENOTSUP;
    return -1;
  default:
    errno = EINVAL;
    return -1;
  }
}

int timer_create(clockid_t clock_id, struct sigevent *__restrict sevp,
                 timer_t *__restrict timerid) {
  if (timerid == NULL) {
    errno = EFAULT;
    return -1;
  }
  int32_t raw_clock = 0;
  if (__waffle_decode_clock_id(clock_id, &raw_clock) < 0) return -1;
  if (raw_clock != CLOCKID_REALTIME && raw_clock != CLOCKID_MONOTONIC) {
    errno = EINVAL;
    return -1;
  }
  int32_t notify = 0;
  int32_t signo = 0;
  uint32_t sival_lo = 0;
  uint32_t sival_hi = 0;
  if (decode_sigevent(sevp, &notify, &signo, &sival_lo, &sival_hi) < 0)
    return -1;
  int32_t id = 0;
  int32_t rc =
      __waffle_rp_timer_create(raw_clock, notify, signo, sival_lo, sival_hi, &id);
  if (rc < 0) return fail(rc);
  *timerid = (timer_t)(intptr_t)id;
  return 0;
}

int timer_settime(timer_t timerid, int flags,
                  const struct itimerspec *__restrict value,
                  struct itimerspec *__restrict ovalue) {
  if (value == NULL) {
    errno = EFAULT;
    return -1;
  }
  int32_t raw_id = 0;
  if (decode_timer_id(timerid, &raw_id) < 0) return -1;
  struct __waffle_raw_itimerspec raw_new;
  struct __waffle_raw_itimerspec raw_old;
  __waffle_pack_itimerspec(value, &raw_new);
  int32_t rc = __waffle_rp_timer_settime(raw_id, flags, &raw_new,
                                         ovalue ? &raw_old : NULL);
  if (rc < 0) return fail(rc);
  if (ovalue != NULL) __waffle_unpack_itimerspec(&raw_old, ovalue);
  return 0;
}

int timer_gettime(timer_t timerid, struct itimerspec *value) {
  if (value == NULL) {
    errno = EFAULT;
    return -1;
  }
  int32_t raw_id = 0;
  if (decode_timer_id(timerid, &raw_id) < 0) return -1;
  struct __waffle_raw_itimerspec raw;
  int32_t rc = __waffle_rp_timer_gettime(raw_id, &raw);
  if (rc < 0) return fail(rc);
  __waffle_unpack_itimerspec(&raw, value);
  return 0;
}

int timer_getoverrun(timer_t timerid) {
  int32_t raw_id = 0;
  if (decode_timer_id(timerid, &raw_id) < 0) return -1;
  int32_t rc = __waffle_rp_timer_getoverrun(raw_id);
  if (rc < 0) return fail(rc);
  return (int)rc;
}

int timer_delete(timer_t timerid) {
  int32_t raw_id = 0;
  if (decode_timer_id(timerid, &raw_id) < 0) return -1;
  int32_t rc = __waffle_rp_timer_delete(raw_id);
  if (rc < 0) return fail(rc);
  return 0;
}
