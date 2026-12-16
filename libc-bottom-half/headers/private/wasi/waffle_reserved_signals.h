#ifndef __wasi_waffle_reserved_signals_h
#define __wasi_waffle_reserved_signals_h

#include <signal.h>
#include <stdint.h>
#include <string.h>

// Signals 32 to 34 belong to libc's thread code, as in musl: SIGTIMER is 32,
// SIGCANCEL is 34 and 33 is unused. SIGRTMIN is 35. Applications cannot
// install, raise, send, block, wait for or see them.
#define WAFFLE_RESERVED_SIGNAL_FIRST 32
#define WAFFLE_RESERVED_SIGNAL_LAST 34
// SIGCANCEL, pthread_cancel's signal (pthread_impl.h). libc's dispatcher
// answers it without an application handler (wasi/waffle_cancel.h).
#define WAFFLE_SIGCANCEL 34
// On wasm32-wasip1-threads raise() on a secondary thread is
// pthread_kill(pthread_self(), sig). __waffle_raise_on_thread returns this for
// the image's main thread, which keeps runtime_proc.signal's raise.
#define WAFFLE_RAISE_MAIN_THREAD (-1)

// Bit n - 1 of the 64-bit wire set is signal n.
#define WAFFLE_SIGSET_BIT(sig) (UINT64_C(1) << ((sig) - 1))
#define WAFFLE_RESERVED_SIGNAL_BITS                                            \
  ((WAFFLE_SIGSET_BIT(WAFFLE_RESERVED_SIGNAL_LAST + 1) -                      \
    WAFFLE_SIGSET_BIT(WAFFLE_RESERVED_SIGNAL_FIRST)))

static inline int __waffle_reserved_signal(int sig) {
  return sig >= WAFFLE_RESERVED_SIGNAL_FIRST &&
         sig <= WAFFLE_RESERVED_SIGNAL_LAST;
}

// A signal an application may name: 1 to _NSIG - 1 without the reserved ones.
static inline int __waffle_application_signal(int sig) {
  return sig >= 1 && sig < _NSIG && !__waffle_reserved_signal(sig);
}

// The host's 64-bit set from an application sigset, without reserved signals.
static inline uint64_t __waffle_application_sigset(const sigset_t *set) {
  uint64_t bits;
  memcpy(&bits, set, sizeof bits);
  return bits & ~WAFFLE_RESERVED_SIGNAL_BITS;
}

// Stores a host set into an application sigset, without reserved signals.
static inline void __waffle_store_application_sigset(sigset_t *set,
                                                     uint64_t bits) {
  bits &= ~WAFFLE_RESERVED_SIGNAL_BITS;
  memset(set, 0, sizeof *set);
  memcpy(set, &bits, sizeof bits);
}

#endif
