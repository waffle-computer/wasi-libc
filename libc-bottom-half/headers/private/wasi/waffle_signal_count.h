#ifndef __wasi_waffle_signal_count_h
#define __wasi_waffle_signal_count_h

// A signal handler that runs during memory.atomic.wait32 makes the instruction
// return as if it had been woken. The dispatcher counts the handlers each
// thread runs, so a futex wait can tell the two apart and report EINTR.
//
// futex.o defines the count on wasm32-wasip1-threads, so a program that links
// no futex wait counts nothing. wasm32-wasip1 has no waits to interrupt.

#ifdef __wasi_pthread_exit__
// Counts a handler the calling thread has run; `restart` is nonzero when its
// action carried SA_RESTART.
__attribute__((__weak__, __visibility__("hidden"))) void
__waffle_signal_count(int restart);

static inline void __waffle_signal_handler_ran(int restart) {
  if (&__waffle_signal_count)
    __waffle_signal_count(restart);
}
#else
static inline void __waffle_signal_handler_ran(int restart) { (void)restart; }
#endif

#endif
