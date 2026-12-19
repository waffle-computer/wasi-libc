#ifndef __wasi_waffle_signal_lock_h
#define __wasi_waffle_signal_lock_h

#include <wasi/version.h>

// A checkpoint can run a handler even without a syscall. Start before
// acquiring a lock (including the wait), and end after releasing it.
// A program without a dispatcher gains no signal imports.
#ifdef __wasip1__
#ifdef __WAFFLE_SIGNAL_LOCK_DEFINED
#define __WAFFLE_LOCK_HOOK __attribute__((__visibility__("hidden")))
#else
#define __WAFFLE_LOCK_HOOK __attribute__((__weak__, __visibility__("hidden")))
#endif
__WAFFLE_LOCK_HOOK void __waffle_signal_lock_enter(void);
__WAFFLE_LOCK_HOOK void __waffle_signal_lock_leave(void);
#undef __WAFFLE_LOCK_HOOK
#endif

#ifndef __WAFFLE_SIGNAL_LOCK_DEFINED
static inline void __waffle_lock_enter(void) {
#ifdef __wasip1__
  if (__waffle_signal_lock_enter && __waffle_signal_lock_leave)
    __waffle_signal_lock_enter();
#endif
}

static inline void __waffle_lock_leave(void) {
#ifdef __wasip1__
  if (__waffle_signal_lock_enter && __waffle_signal_lock_leave)
    __waffle_signal_lock_leave();
#endif
}
#endif
#endif
