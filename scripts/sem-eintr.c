// A signal handler ends sem_wait and sem_timedwait with EINTR, as on Linux.
//
// Wasmtime delivers no signals, so this covers what one thread can force: it
// scripts the futex wait that sem_timedwait calls, records the wakes, and makes
// the dispatcher's calls itself. Waffle's pthread conformance programs cover
// real handlers.
#include <errno.h>
#include <limits.h>
#include <semaphore.h>
#include <signal.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <wasi/libc.h>
#include <wasi/waffle_signal_modes.h>
#include <wasi/waffle_wait_signal.h>

#include "pthread_impl.h"

#define SHORT_NS 1000000
// About 317 years, more than 64-bit nanoseconds hold.
#define LONG_SECONDS 10000000000
#define MAX_WAITS 4

typedef int futex_wait(volatile int *, int, clockid_t, const struct timespec *, unsigned,
                       volatile int *);
futex_wait __real___wasilibc_futex_wait_cp, __wrap___wasilibc_futex_wait_cp;
void __real___wake(volatile void *, int, int);
void __wrap___wake(volatile void *, int, int);
int __wasilibc_futex_wait_atomic_wait(volatile void *, int, int64_t, volatile int *);
int __wasilibc_futex_wait_maybe_busy(volatile void *, int, int64_t, volatile int *);
int32_t __waffle_signal_dispatch(void);

static sem_t sem;
static struct {
  int results[MAX_WAITS], posts[MAX_WAITS];
  int waits, wakes, last_count;
} script;
static int64_t waited_ns;

static void expect(int condition, const char *what) {
  if (condition) return;
  printf("FAIL: %s\n", what);
  fflush(stdout);
  _Exit(1);
}

int __wrap___wasilibc_futex_wait_cp(volatile int *addr, int val, clockid_t clock,
                                    const struct timespec *at, unsigned flags,
                                    volatile int *cancel) {
  expect(addr == sem.__val && script.waits < MAX_WAITS, "an unexpected wait");
  int wait = script.waits++;
  if (script.posts[wait]) expect(!sem_post(&sem), "sem_post");
  return script.results[wait];
}

void __wrap___wake(volatile void *addr, int count, int priv) {
  if (addr == sem.__val) {
    script.wakes++;
    script.last_count = count;
  }
  __real___wake(addr, count, priv);
}

// Every futex wait passes through this hook. It sleeps only for a short one.
int __wasilibc_futex_wait_maybe_busy(volatile void *addr, int val, int64_t max_wait_ns,
                                     volatile int *cancel) {
  waited_ns = max_wait_ns;
  if (max_wait_ns < 0 || max_wait_ns > SHORT_NS) return -ETIMEDOUT;
  return __wasilibc_futex_wait_atomic_wait(addr, val, max_wait_ns, cancel);
}

static int value(void) {
  int units = -1;
  sem_getvalue(&sem, &units);
  return units;
}

static void prepare(void) {
  script = (typeof(script)){0};
  sem_init(&sem, 0, 0);
}

static void waits_fail(int (*wait)(void), int posted) {
  prepare();
  script.results[0] = -EINTR;
  script.posts[0] = posted;
  errno = 0;
  expect(wait() == -1 && errno == EINTR, "the wait did not fail with EINTR");
  expect(script.waits == 1, "an interrupted wait slept again");
  expect(value() == posted, "an interrupted wait took a unit");
  expect(sem.__val[1] == 0, "an interrupted wait still counts as a waiter");
  // It may have consumed the post's wake, so it wakes another waiter.
  expect(script.wakes == posted + 1 && script.last_count == 1, "the wake was not passed on");
}

static int wait_plain(void) { return sem_wait(&sem); }

static int wait_timed(void) {
  struct timespec at;
  clock_gettime(CLOCK_REALTIME, &at);
  at.tv_sec += LONG_SECONDS;
  return sem_timedwait(&sem, &at);
}

static void waits_on_after_a_wake(void) {
  prepare();
  script.posts[1] = 1;
  expect(wait_plain() == 0, "sem_wait did not take the unit");
  expect(script.waits == 2 && script.wakes == 1, "a wake without a unit ended sem_wait");
}

static int wait_for(const struct timespec *at) {
  static volatile int word;
  return __real___wasilibc_futex_wait_cp(&word, 0, CLOCK_REALTIME, at,
                                         __WASILIBC_FUTEX_TIMESPEC_ABSOLUTE, NULL);
}

static void deadlines(void) {
  struct timespec at;
  clock_gettime(CLOCK_REALTIME, &at);
  at.tv_sec += LONG_SECONDS;
  wait_for(&at);
  expect(waited_ns == INT64_MAX, "a very long wait is not the longest one");
  waited_ns = 0;
  at.tv_sec = INT64_MAX;
  wait_for(&at);
  expect(waited_ns == INT64_MAX, "the latest deadline is not the longest wait");
  waited_ns = 0;
  at.tv_sec = INT64_MIN;
  expect(wait_for(&at) == -ETIMEDOUT && waited_ns == 0, "the earliest deadline has not passed");
}

static void earlier_handler(void) {
  __waffle_wait_signal_handled(__waffle_wait_signal_take(), 0);
  static volatile int word;
  struct timespec duration = {.tv_nsec = SHORT_NS};
  int result = __real___wasilibc_futex_wait_cp(&word, 0, CLOCK_REALTIME, &duration, 0, NULL);
  expect(result == -ETIMEDOUT, "the short wait did not time out");
  expect(__waffle_wait_signal_take() == WAFFLE_WAIT_SIGNAL_NONE,
         "a wait kept the mark of an earlier handler");
}

// The dispatcher's calls into the kernel. Each claim takes the next signal of
// `pending`, and a signal in `checkpoint` is delivered as soon as the first
// dispatcher leaves its critical section, as a checkpoint there would.
static struct {
  int pending[2], claimed, checkpoint;
} signals;

int __wrap___waffle_runtime_claim_signal(void *info) {
  (void)info;
  return signals.claimed < 2 ? signals.pending[signals.claimed++] : 0;
}

int __wrap___waffle_runtime_signal(int signal, int mode) {
  if (mode == RP_SIGNAL_CRITICAL_EXIT && signals.checkpoint) {
    signals.checkpoint = 0;
    __waffle_signal_dispatch();
  }
  return 0;
}

int __wrap___waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  if (old) *old = 0;
  return 0;
}

static int nested;

static void on_signal(int signal) {
  (void)signal;
  if (nested) {
    nested = 0;
    __waffle_signal_dispatch();
  }
}

static void install(int signal, int restarts) {
  struct sigaction action;
  memset(&action, 0, sizeof action);
  action.sa_handler = on_signal;
  action.sa_flags = restarts ? SA_RESTART : 0;
  expect(!sigaction(signal, &action, NULL), "sigaction");
}

enum second { CHECKPOINT, IN_HANDLER, AFTERWARDS };

// The first handler that interrupts a wait decides. A second one that a
// checkpoint delivers right after the first leaves its critical section, one
// raised in the handler, and one delivered after it have no say.
static void first_handler_decides(int restarts, enum second second) {
  install(SIGUSR1, restarts);
  install(SIGUSR2, !restarts);
  signals = (typeof(signals)){.pending = {SIGUSR1, SIGUSR2}, .checkpoint = second == CHECKPOINT};
  nested = second == IN_HANDLER;
  __waffle_wait_signal_take();
  __waffle_signal_dispatch();
  if (second == AFTERWARDS) __waffle_signal_dispatch();
  expect(signals.claimed == 2, "the second signal was not delivered");
  int first = restarts ? WAFFLE_WAIT_SIGNAL_RESTARTS : WAFFLE_WAIT_SIGNAL_INTERRUPTS;
  expect(__waffle_wait_signal_take() == first, "a later handler decided");
}

static void results(void) {
  const int none = WAFFLE_WAIT_SIGNAL_NONE, restarts = WAFFLE_WAIT_SIGNAL_RESTARTS,
            interrupts = WAFFLE_WAIT_SIGNAL_INTERRUPTS;
  expect(__waffle_wait_signal_result(none, -1) == 0 && __waffle_wait_signal_result(none, 0) == 0,
         "a wake is not an interruption");
  expect(__waffle_wait_signal_result(restarts, -1) == 0, "SA_RESTART without a deadline");
  expect(__waffle_wait_signal_result(restarts, 0) == -EINTR, "SA_RESTART with a deadline");
  expect(__waffle_wait_signal_result(interrupts, -1) == -EINTR, "a handler without a deadline");
  expect(__waffle_wait_signal_result(interrupts, 0) == -EINTR, "a handler with a deadline");
}

int main(void) {
  for (int posted = 0; posted < 2; ++posted) {
    waits_fail(wait_plain, posted);
    waits_fail(wait_timed, posted);
  }
  waits_on_after_a_wake();
  deadlines();
  earlier_handler();
  for (int restarts = 0; restarts < 2; ++restarts)
    for (enum second second = CHECKPOINT; second <= AFTERWARDS; ++second)
      first_handler_decides(restarts, second);
  results();
  puts("sem eintr ok");
  return 0;
}
