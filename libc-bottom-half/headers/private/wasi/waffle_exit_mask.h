#ifndef __wasi_waffle_exit_mask_h
#define __wasi_waffle_exit_mask_h

// The mask a main thread leaves behind when it calls pthread_exit while other
// threads live. Main parks, so the kernel still counts it as a thread that can
// take signals, and it must block them all.
//
// The choice matters only once a thread's mask can differ from main's or a
// signal can have a handler. The calls that do either link a function that
// blocks main's signals, and pthread_exit calls it when it is there:
// - sigaction, pthread_sigmask, sigsuspend, epoll_pwait and epoll_pwait2 link
//   __waffle_signal_block_exit (waffle-signal-mask.c);
// - ppoll and pselect link __waffle_poll_block_exit (waffle-poll-mask.c),
//   which blocks through a profile hook. Without the profile they ignore their
//   mask, so a stock link gains no import.
// Each of those calls has an archive member without calls that change neither,
// so poll, select, epoll_wait, raise, kill and the rest link nothing here.

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <wasi/waffle_reserved_signals.h>

// signal_mask's NO_DISPATCH flag: run no handler before it returns.
#define WAFFLE_SIGMASK_NO_DISPATCH 0x100

__attribute__((__import_module__("runtime_proc"), __import_name__("signal_mask")))
int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old);

#ifdef __wasm_atomics__
__attribute__((__visibility__("hidden"))) void __waffle_signal_block_exit(void);

// Link __waffle_signal_block_exit from the object that uses this. Section
// collection drops both again in a program that never calls pthread_exit.
#define WAFFLE_LINK_EXIT_MASK(name)                                            \
  __attribute__((__visibility__("hidden"))) void (*const name)(void) =         \
      __waffle_signal_block_exit

// pthread_exit on the main thread, inside its deferral: nothing dispatches
// here. The result is ignored, as the exit is already certain.
static inline void __waffle_block_application_signals(void) {
  uint64_t application = ~WAFFLE_RESERVED_SIGNAL_BITS;
  (void)__waffle_runtime_signal_mask(SIG_BLOCK | WAFFLE_SIGMASK_NO_DISPATCH,
                                     &application, NULL);
}
#else
#define WAFFLE_LINK_EXIT_MASK(name)                                            \
  _Static_assert(1, "a program without threads has no pthread_exit to mask")
#endif

#endif
