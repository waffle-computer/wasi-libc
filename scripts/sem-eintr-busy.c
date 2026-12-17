// A main thread that polls instead of sleeping sees the handler that ran during
// a pass, also when that pass also finds a post or passes the deadline.
//
// Wasmtime delivers no signals, so a wrapped clock_gettime stands in for the
// checkpoint at its entry: on the chosen call it does what a handler and a
// sibling would.
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <wasi/libc.h>
#include <wasi/waffle_wait_signal.h>

#define NSEC_PER_SEC 1000000000
#define DEADLINE_NS NSEC_PER_SEC
// The first call in the loop; the one before it reads the start.
#define FIRST_PASS 2

int __real_clock_gettime(clockid_t, struct timespec *);
int __wasilibc_futex_wait_maybe_busy(volatile void *, int, int64_t, volatile int *);

enum event { POSTS = 1, PASSES_DEADLINE = 2 };

static volatile int word;
static struct {
  int calls, handler, events;
  int64_t skew_ns;
} pass;

int __wrap_clock_gettime(clockid_t clock, struct timespec *now) {
  int result = __real_clock_gettime(clock, now);
  if (++pass.calls == FIRST_PASS) {
    if (pass.handler != WAFFLE_WAIT_SIGNAL_NONE)
      __waffle_wait_signal_handled(__waffle_wait_signal_take(),
                                   pass.handler == WAFFLE_WAIT_SIGNAL_RESTARTS);
    if (pass.events & POSTS) word = 1;
    if (pass.events & PASSES_DEADLINE) pass.skew_ns = 2 * DEADLINE_NS;
  }
  now->tv_sec += pass.skew_ns / NSEC_PER_SEC;
  return result;
}

static int failures;

static void expect(int handler, int events, int wanted, const char *name) {
  pass = (typeof(pass)){.handler = handler, .events = events};
  word = 0;
  int result = __wasilibc_futex_wait_maybe_busy(&word, 0, DEADLINE_NS, NULL);
  if (result == wanted) return;
  printf("FAIL: %s: %d, not %d\n", name, result, wanted);
  failures++;
}

int main(void) {
  __wasilibc_enable_futex_busywait_on_current_thread();
  const int none = WAFFLE_WAIT_SIGNAL_NONE, restarts = WAFFLE_WAIT_SIGNAL_RESTARTS,
            interrupts = WAFFLE_WAIT_SIGNAL_INTERRUPTS;
  expect(none, POSTS, 0, "a post");
  expect(none, PASSES_DEADLINE, -ETIMEDOUT, "the deadline");
  expect(interrupts, POSTS, -EINTR, "a handler that posts");
  expect(interrupts, PASSES_DEADLINE, -EINTR, "a handler that outlasts the deadline");
  // Any handler ends a wait with a deadline.
  expect(restarts, POSTS, -EINTR, "an SA_RESTART handler that posts");
  expect(restarts, PASSES_DEADLINE, -EINTR, "an SA_RESTART handler that outlasts the deadline");
  if (!failures) puts("sem eintr busy ok");
  return failures != 0;
}
