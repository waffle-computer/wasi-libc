#ifndef __wasi_waffle_wait_signal_h
#define __wasi_waffle_wait_signal_h

// How a futex wait learns that a signal handler ended it.
//
// The handlers that run during memory.atomic.wait32 make the instruction return
// as if it had been woken. Each thread therefore keeps one mark: the wait clears
// it directly before it sleeps and reads it directly after, and the dispatcher
// sets it for a handler.
//
// The first handler that interrupts a wait decides, as on Linux, where the
// kernel chooses to restart the call before it enters that handler. The
// dispatcher takes the mark while signals are still deferred and writes it once
// the handler has returned. A signal delivered in between, a raise() in the
// handler or a wait of its own therefore changes nothing for the interrupted
// wait. A siglongjmp out of the handler
// abandons that wait, and the next one clears the mark.
//
// futex.o defines the mark's accessor on wasm32-wasip1-threads, so a program
// that links no futex wait keeps none. wasm32-wasip1 has no waits to interrupt.

#include <errno.h>
#include <stdint.h>

enum waffle_wait_signal {
  WAFFLE_WAIT_SIGNAL_NONE,
  // The handler's action has SA_RESTART.
  WAFFLE_WAIT_SIGNAL_RESTARTS,
  WAFFLE_WAIT_SIGNAL_INTERRUPTS,
};

// What a futex wait returns for the mark it read: -EINTR, or 0 for a wake. As in
// Linux's futex wait, any handler ends a wait with a deadline, and only one
// without SA_RESTART ends a wait without (a negative `max_wait_ns`).
static inline int __waffle_wait_signal_result(int mark, int64_t max_wait_ns) {
  if (mark == WAFFLE_WAIT_SIGNAL_INTERRUPTS)
    return -EINTR;
  return mark == WAFFLE_WAIT_SIGNAL_RESTARTS && max_wait_ns >= 0 ? -EINTR : 0;
}

#ifdef __wasi_pthread_exit__
// Sets the calling thread's mark and returns the previous one.
__attribute__((__weak__, __visibility__("hidden"))) int
__waffle_wait_signal_swap(int mark);

static inline int __waffle_wait_signal_take(void) {
  return &__waffle_wait_signal_swap
             ? __waffle_wait_signal_swap(WAFFLE_WAIT_SIGNAL_NONE)
             : WAFFLE_WAIT_SIGNAL_NONE;
}

// `earlier` is what __waffle_wait_signal_take returned before the handler, and
// `restarts` is nonzero when the handler's action has SA_RESTART.
static inline void __waffle_wait_signal_handled(int earlier, int restarts) {
  if (!&__waffle_wait_signal_swap)
    return;
  int own = restarts ? WAFFLE_WAIT_SIGNAL_RESTARTS
                     : WAFFLE_WAIT_SIGNAL_INTERRUPTS;
  __waffle_wait_signal_swap(earlier == WAFFLE_WAIT_SIGNAL_NONE ? own : earlier);
}
#else
static inline int __waffle_wait_signal_take(void) {
  return WAFFLE_WAIT_SIGNAL_NONE;
}

static inline void __waffle_wait_signal_handled(int earlier, int restarts) {
  (void)earlier;
  (void)restarts;
}
#endif

#endif
