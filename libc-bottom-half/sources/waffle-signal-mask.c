// pthread_sigmask and the mask a main thread leaves behind, over Waffle's
// runtime_proc.signal_mask import.
//
// A thread's mask can differ from main's only in a program that links
// pthread_sigmask, and a signal has a handler only in one that links
// sigaction. Both pull this archive member, so pthread_exit finds
// __waffle_signal_block_exit in exactly those programs. raise, kill and the
// other signal calls live in waffle-signal-ops.c and gain no signal_mask import.

#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <wasi/waffle_fork.h>
#include <wasi/waffle_reserved_signals.h>

// signal_mask's NO_DISPATCH flag: run no handler before it returns.
#define RP_SIGMASK_NO_DISPATCH 0x100

__attribute__((__import_module__("runtime_proc"), __import_name__("signal_mask")))
int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old);

// Pull waffle-abort.o whenever a program links pthread_sigmask so abort()
// resolves __waffle_abort even without waffle-process.o.
extern void __waffle_abort(void);
static void (*const __waffle_signal_mask_abort_link)(void) = __waffle_abort;

static void keep_abort_linked(void) {
  (void)*(void (*const volatile *)(void))&__waffle_signal_mask_abort_link;
}

static int check_fork_landing(int rc) {
  if (rc > 0 && __waffle_fork_longjmp) __waffle_fork_longjmp();
  return rc;
}

int pthread_sigmask(int how, const sigset_t *restrict set, sigset_t *restrict old) {
  keep_abort_linked();
  if (set && how != SIG_BLOCK && how != SIG_UNBLOCK && how != SIG_SETMASK) return EINVAL;
  uint64_t bits = set ? __waffle_application_sigset(set) : 0;
  uint64_t previous = 0;
  // The host dispatches any newly unblocked handled signals before returning.
  int result = check_fork_landing(__waffle_runtime_signal_mask(how, set ? &bits : 0, &previous));
  if (result < 0) return -result;
  if (old) __waffle_store_application_sigset(old, previous);
  return 0;
}

#ifdef __wasm_atomics__
// pthread_exit on the main thread, inside its deferral: nothing dispatches here.
// The result is ignored, as the exit is already certain.
__attribute__((__visibility__("hidden"))) void
__waffle_signal_block_exit(void) {
  uint64_t application = ~WAFFLE_RESERVED_SIGNAL_BITS;
  (void)__waffle_runtime_signal_mask(SIG_BLOCK | RP_SIGMASK_NO_DISPATCH,
                                     &application, NULL);
}
#endif
