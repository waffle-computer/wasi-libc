// The clocks of a process and of a thread. The same program passes on Linux, where a process can
// also read the clocks of others: cc -pthread scripts/cpu-clocks.c
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);          \
      _Exit(1);                                                                \
    }                                                                          \
  } while (0)

#if !defined _POSIX_CPUTIME || _POSIX_CPUTIME < 0 || !defined _POSIX_THREAD_CPUTIME || \
    _POSIX_THREAD_CPUTIME < 0
#error "the headers deny the clocks"
#endif

#ifdef __wasm__
// A kernel whose clocks each tell a time of their own.
enum { PROCESS = 2, THREAD = 3, RESOLUTION = 1000 };
#define TOLD(clock) (UINT64_C(5000000000) * (clock) + 7)

int32_t __wrap___imported_wasi_snapshot_preview1_clock_time_get(int32_t clock, int64_t precision,
                                                                int32_t out) {
  (void)precision;
  *(uint64_t *)(uintptr_t)out = TOLD(clock);
  return 0;
}
int32_t __wrap___imported_wasi_snapshot_preview1_clock_res_get(int32_t clock, int32_t out) {
  CHECK(clock == PROCESS || clock == THREAD);
  *(uint64_t *)(uintptr_t)out = RESOLUTION;
  return 0;
}
static void reads(clockid_t clock, int number) {
  struct timespec now, unit;
  CHECK(clock_gettime(clock, &now) == 0);
  CHECK(now.tv_sec == 5 * number && now.tv_nsec == 7);
  CHECK(clock_getres(clock, &unit) == 0 && unit.tv_sec == 0 && unit.tv_nsec == RESOLUTION);
}
#ifdef PROFILE
enum { SELF = 40, OTHER = 41 };
int32_t __wrap___waffle_rp_process_id(void) { return SELF; }
int32_t __wrap___waffle_rp_getsid(int32_t pid) { return pid == OTHER ? 1 : -ESRCH; }
#endif
#else
enum { PROCESS, THREAD };
static void reads(clockid_t clock, int number) {
  (void)number;
  struct timespec now, unit;
  CHECK(clock_gettime(clock, &now) == 0 && clock_getres(clock, &unit) == 0);
}
#endif

// Above the highest number that Linux gives to a process.
enum { NOBODY = (1 << 22) + 1 };

static void own_thread(void) {
  clockid_t clock;
  CHECK(pthread_getcpuclockid(pthread_self(), &clock) == 0);
  reads(clock, THREAD);
}

#if defined _REENTRANT && !defined PROFILE
static pthread_barrier_t both;
static void *thread(void *unused) {
  own_thread();
  pthread_barrier_wait(&both);
  pthread_barrier_wait(&both);
  return unused;
}
static void threads(void) {
  pthread_t other;
  clockid_t clock = CLOCK_REALTIME;
  CHECK(pthread_barrier_init(&both, NULL, 2) == 0);
  CHECK(pthread_create(&other, NULL, thread, NULL) == 0);
  pthread_barrier_wait(&both);
#ifdef __wasm__
  CHECK(pthread_getcpuclockid(other, &clock) == ENOENT && clock == CLOCK_REALTIME);
#else
  CHECK(pthread_getcpuclockid(other, &clock) == 0);
#endif
  pthread_barrier_wait(&both);
  // A thread that has ended and waits for its join has no clock.
  int refused = 0;
  while ((refused = pthread_getcpuclockid(other, &clock)) != ESRCH) {
#ifdef __wasm__
    CHECK(refused == ENOENT);
#endif
    usleep(1000);
  }
  CHECK(pthread_join(other, NULL) == 0);
}
#endif

int main(void) {
  clockid_t clock;
  struct timespec none = {0, 0};
  reads(CLOCK_PROCESS_CPUTIME_ID, PROCESS);
  reads(CLOCK_THREAD_CPUTIME_ID, THREAD);
  own_thread();

  CHECK(clock_getcpuclockid(0, &clock) == 0);
  reads(clock, PROCESS);
  CHECK(clock_getcpuclockid(NOBODY, &clock) == ESRCH);
#ifdef __wasm__
  CHECK(clock_getcpuclockid(-1, &clock) == ESRCH);
  CHECK(clock_getcpuclockid(INT_MIN, &clock) == ESRCH);
#endif
#ifdef PROFILE
  CHECK(clock_getcpuclockid(getpid(), &clock) == 0);
  reads(clock, PROCESS);
  clock = CLOCK_REALTIME;
  CHECK(clock_getcpuclockid(OTHER, &clock) == EPERM && clock == CLOCK_REALTIME);
#endif

  CHECK(clock_nanosleep(CLOCK_THREAD_CPUTIME_ID, 0, &none, NULL) == EINVAL);
  CHECK(clock_nanosleep(CLOCK_THREAD_CPUTIME_ID, TIMER_ABSTIME, &none, NULL) == EINVAL);
#if defined __wasm__ && !defined PROFILE
  CHECK(clock_nanosleep(CLOCK_PROCESS_CPUTIME_ID, 0, &none, NULL) == ENOTSUP);
  CHECK(clock_nanosleep(CLOCK_PROCESS_CPUTIME_ID, TIMER_ABSTIME, &none, NULL) == ENOTSUP);
#endif

  pthread_condattr_t attributes;
  CHECK(pthread_condattr_init(&attributes) == 0);
  CHECK(pthread_condattr_setclock(&attributes, CLOCK_PROCESS_CPUTIME_ID) == EINVAL);
  CHECK(pthread_condattr_setclock(&attributes, CLOCK_THREAD_CPUTIME_ID) == EINVAL);
#if defined _REENTRANT && !defined PROFILE
  threads();
#endif
  puts("cpu clocks ok");
}
