// Linearizable sigaction() table and host-invoked signal dispatch prelude over
// Waffle's kernel.
//
// One shared implementation owns actions[], action_set[], sigaction_lock,
// sigaction() and the dispatch prelude invoked by waffle-signal-dispatch.o's
// exported __waffle_signal_dispatch() -> i32 thunk.

#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_exit_mask.h>
#include <wasi/waffle_fork.h>
#include <wasi/waffle_reserved_signals.h>
#include <wasi/waffle_siginfo_decode.h>
#define __WAFFLE_SIGNAL_LOCK_DEFINED
#include <wasi/waffle_signal_lock.h>
#include <wasi/waffle_signal_modes.h>
#ifndef __wasm_atomics__
#define __WAFFLE_VFORK_STATE_DEFINED
#include <wasi/waffle_vfork.h>
#endif
#include <wasi/waffle_wait_signal.h>

#define WAFFLE_IMPORT(name) \
  __attribute__((__import_module__("runtime_proc"), __import_name__(#name)))


WAFFLE_IMPORT(signal) int __waffle_runtime_signal(int signal, int mode);
WAFFLE_IMPORT(claim_signal)
int __waffle_runtime_claim_signal(struct waffle_raw_siginfo *out_info);

// Defined in waffle-signal-dispatch.s. Referenced from __sigaction() so linking
// sigaction() or signal() pulls the exported __waffle_signal_dispatch thunk
// from libc.a without pulling it for stock WASI or abort()-only binaries.
extern int32_t __waffle_signal_dispatch(void);
static int32_t (*const __waffle_signal_dispatch_anchor)(void) =
    __waffle_signal_dispatch;

// Pull waffle-abort.o whenever a program links sigaction() or signal() so
// abort() resolves __waffle_abort even without waffle-process.o.
extern void __waffle_abort(void);
__attribute__((__visibility__("hidden"))) void (*const __waffle_signal_abort_link)(void) =
    __waffle_abort;

// A program that links sigaction() can catch a signal.
WAFFLE_LINK_EXIT_MASK(__waffle_signal_block_exit_link);

__attribute__((__visibility__("hidden"))) int __sigaction(
    int, const struct sigaction *, struct sigaction *);

static struct sigaction actions[_NSIG];
static uint8_t action_set[_NSIG];
#ifdef __wasm_atomics__
static uint32_t sigaction_lock;
// Only the threaded continuation profile needs an early fork refusal.
__attribute__((__weak__, __visibility__("hidden"))) void
__waffle_fork_handler(void *frame, int entering);
#endif

__attribute__((__visibility__("hidden"))) void
__waffle_signal_defer_enter(void) {
  __waffle_runtime_signal(0, RP_SIGNAL_CRITICAL_ENTER);
}

__attribute__((__visibility__("hidden"))) int
__waffle_signal_defer_exit(void) {
  return __waffle_runtime_signal(0, RP_SIGNAL_CRITICAL_EXIT_DISPATCH);
}

// A checkpoint or import may try delivery at any depth, including
// during a first handler installation on a peer. Leave the signal
// unclaimed. Only a refused delivery needs a trip back to the kernel.
static _Thread_local volatile unsigned lock_depth;
static _Thread_local volatile _Bool retry;

void __waffle_signal_lock_enter(void) {
  if (!lock_depth++) retry = 0;
}

void __waffle_signal_lock_leave(void) {
  if (--lock_depth || !retry) return;
  // Pair the dispatching exit even on a retry. The caller may already
  // be in a kernel section (for example a socket call or thread exit).
  __waffle_signal_defer_enter();
  __waffle_signal_defer_exit();
}

static void lock_sigaction(void) {
#ifdef __wasm_atomics__
  while (__atomic_exchange_n(&sigaction_lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
    __builtin_wasm_memory_atomic_wait32((int32_t *)&sigaction_lock, 1, -1);
  }
#endif
}

static void unlock_sigaction(void) {
#ifdef __wasm_atomics__
  __atomic_store_n(&sigaction_lock, 0u, __ATOMIC_RELEASE);
  __builtin_wasm_memory_atomic_notify((int32_t *)&sigaction_lock, 1u);
#endif
}

#ifdef __wasm_atomics__
__attribute__((__visibility__("hidden"))) void
__waffle_signal_atfork(int who) {
  if (who < 0) {
    lock_sigaction();
  } else if (who == 0) {
    unlock_sigaction();
  } else {
    __atomic_store_n(&sigaction_lock, 0u, __ATOMIC_RELAXED);
  }
}
#else
unsigned __waffle_signal_save_actions(struct waffle_set_action *saved) {
  unsigned count = 0;
  for (int sig = 1; sig < _NSIG; sig++) {
    if (!action_set[sig]) continue;
    if (saved) saved[count] = (struct waffle_set_action){sig, actions[sig]};
    count++;
  }
  return count;
}

void __waffle_signal_restore_actions(const struct waffle_set_action *saved,
                                     unsigned count) {
  // A child that was killed inside a lock, as in malloc, never left it.
  lock_depth = 0;
  memset(actions, 0, sizeof actions);
  memset(action_set, 0, sizeof action_set);
  for (unsigned i = 0; i < count; i++) {
    actions[saved[i].signal] = saved[i].action;
    action_set[saved[i].signal] = 1;
  }
}
#endif

static int fail(int result) {
  if (result >= 0) return result;
  errno = -result;
  return -1;
}

static int kernel_mode(void (*handler)(int)) {
  if (handler == SIG_DFL) return RP_SIGNAL_DEFAULT;
  if (handler == SIG_IGN) return RP_SIGNAL_IGNORE;
  return RP_SIGNAL_HANDLE;
}

static int encode_chld_flags(int sa_flags) {
  int flags = 0;
  if (sa_flags & SA_NOCLDSTOP) flags |= RP_SIGNAL_FLAG_NOCLDSTOP;
  if (sa_flags & SA_NOCLDWAIT) flags |= RP_SIGNAL_FLAG_NOCLDWAIT;
  return flags;
}

// Host-invoked signal dispatch prelude. The host enters criticalDepth before
// calling __waffle_signal_dispatch() and restores it in try/finally on normal
// return or longjmp/siglongjmp unwind.
__attribute__((__visibility__("hidden"))) int32_t
__waffle_signal_dispatch_impl(void) {
  if (lock_depth) {
    retry = 1;
    return RP_DISPATCH_NONE;
  }
  int saved_errno = errno;
  struct waffle_raw_siginfo raw;
  memset(&raw, 0, sizeof raw);

  lock_sigaction();
  int sig = __waffle_runtime_claim_signal(&raw);
  if (sig <= 0 || sig >= _NSIG) {
    unlock_sigaction();
    errno = saved_errno;
    return RP_DISPATCH_NONE;
  }

  // SIGCANCEL interrupts only a cancellation point whose cancel can act; at
  // any other time it is consumed with no effect and the wait restarts.
  if (sig == WAFFLE_SIGCANCEL) {
    unlock_sigaction();
    errno = saved_errno;
    return __waffle_cancel_interrupts()
               ? RP_DISPATCH_RAN | RP_DISPATCH_NO_RESTART
               : RP_DISPATCH_NONE;
  }

  struct sigaction local_act = actions[sig];
  // Defensive guard if a non-cooperating guest installed HANDLE directly via
  // runtime_proc.signal without going through sigaction().
  if (local_act.sa_handler == SIG_DFL || local_act.sa_handler == SIG_IGN ||
      local_act.sa_handler == NULL) {
    unlock_sigaction();
    errno = saved_errno;
    return RP_DISPATCH_NONE;
  }

  uint64_t block = __waffle_application_sigset(&local_act.sa_mask);
  if (!(local_act.sa_flags & SA_NODEFER)) block |= WAFFLE_SIGSET_BIT(sig);
  uint64_t old_mask = 0;
  int mask_rc = __waffle_runtime_signal_mask(SIG_BLOCK | WAFFLE_SIGMASK_NO_DISPATCH,
                                             &block, &old_mask);
  if (mask_rc > 0 && __waffle_fork_longjmp) {
    unlock_sigaction();
    __waffle_fork_longjmp();
  }
  if (mask_rc < 0) {
    unlock_sigaction();
    errno = saved_errno;
    return RP_DISPATCH_NONE;
  }

  if (local_act.sa_flags & SA_RESETHAND) {
    int chld_flags =
        sig == SIGCHLD ? encode_chld_flags(local_act.sa_flags) : 0;
    int reset_rc =
        __waffle_runtime_signal(sig, RP_SIGNAL_DEFAULT | chld_flags);
    if (reset_rc > 0 && __waffle_fork_longjmp) {
      unlock_sigaction();
      __waffle_fork_longjmp();
    }
    if (reset_rc >= 0) {
      actions[sig].sa_handler = SIG_DFL;
      actions[sig].sa_flags &= ~SA_RESETHAND;
    }
  }

  unlock_sigaction();
  // Taken in the critical section: once it ends, a checkpoint can deliver a
  // second signal, and that one must find the mark already taken.
  int earlier = __waffle_wait_signal_take();
#ifdef __wasm_atomics__
  if (__waffle_fork_handler) __waffle_fork_handler(&raw, 1);
#endif
  __waffle_runtime_signal(0, RP_SIGNAL_CRITICAL_EXIT);

  // The handler runs outside the interrupted cancellation point: its own
  // points act, and a siglongjmp out of it leaves the marker clear.
  int point = __waffle_cancel_swap_marker(0);
  if (local_act.sa_flags & SA_SIGINFO) {
    siginfo_t info;
    __waffle_siginfo_from_raw(&info, sig, &raw);
    local_act.sa_sigaction(sig, &info, NULL);
  } else {
    local_act.sa_handler(sig);
  }

  int restore_rc = __waffle_runtime_signal_mask(
      SIG_SETMASK | WAFFLE_SIGMASK_NO_DISPATCH, &old_mask, NULL);
  if (restore_rc > 0 && __waffle_fork_longjmp) __waffle_fork_longjmp();
#ifdef __wasm_atomics__
  if (__waffle_fork_handler) __waffle_fork_handler(&raw, 0);
#endif
  __waffle_cancel_swap_marker(point);
  __waffle_wait_signal_handled(earlier, local_act.sa_flags & SA_RESTART);

  errno = saved_errno;
  // A cancel that can act ends the point with EINTR, even when an earlier
  // handler in the same delivery would restart it. A SIGCANCEL consumed while
  // this handler ran leaves nothing else for the host to see.
  if (__waffle_cancel_interrupts())
    return RP_DISPATCH_RAN | RP_DISPATCH_NO_RESTART;
  return RP_DISPATCH_RAN |
         ((local_act.sa_flags & SA_RESTART) ? RP_DISPATCH_SA_RESTART : 0);
}

static int query_old_action_locked(int sig, struct sigaction *out) {
  if (action_set[sig]) {
    *out = actions[sig];
    return 0;
  }
  int disposition = __waffle_runtime_signal(sig, RP_SIGNAL_QUERY);
  if (disposition < 0) return disposition;
  memset(out, 0, sizeof *out);
  out->sa_handler = disposition == RP_SIGNAL_IGNORE ? SIG_IGN : SIG_DFL;
  return 0;
}

// The recorded action keeps no reserved signal in sa_mask, so a later query
// returns the mask the kernel applies.
static int apply_sigaction_locked(int sig, const struct sigaction *requested) {
  struct sigaction normalized = *requested;
  __waffle_store_application_sigset(
      &normalized.sa_mask, __waffle_application_sigset(&requested->sa_mask));
  const struct sigaction *sa = &normalized;
  struct sigaction prev_act = actions[sig];
  uint8_t prev_set = action_set[sig];
  int mode = kernel_mode(sa->sa_handler);
  int chld_flags = sig == SIGCHLD ? encode_chld_flags(sa->sa_flags) : 0;
  int wire_mode = mode | chld_flags;
  if (mode == RP_SIGNAL_HANDLE) {
    actions[sig] = *sa;
    action_set[sig] = 1;
    int result = __waffle_runtime_signal(sig, wire_mode);
    if (result < 0) {
      actions[sig] = prev_act;
      action_set[sig] = prev_set;
    }
    return result;
  }
  int result = __waffle_runtime_signal(sig, wire_mode);
  if (result >= 0) {
    actions[sig] = *sa;
    action_set[sig] = 1;
  }
  return result;
}

int __sigaction(int sig, const struct sigaction *restrict sa,
                struct sigaction *restrict old) {
  // Keep waffle-signal-dispatch.o and waffle-abort.o pulled in whenever
  // sigaction() or signal() is linked (including under --gc-sections).
  (void)*(int32_t (*const volatile *)(void))&__waffle_signal_dispatch_anchor;
  (void)*(void (*const volatile *)(void))&__waffle_signal_abort_link;

  if (!__waffle_application_signal(sig) ||
      (sa && (sig == SIGKILL || sig == SIGSTOP))) {
    errno = EINVAL;
    return -1;
  }

  __waffle_signal_defer_enter();
  lock_sigaction();

  struct sigaction reported;
  int result = old ? query_old_action_locked(sig, &reported) : 0;
  if (result >= 0 && sa) result = apply_sigaction_locked(sig, sa);
  unlock_sigaction();
  if (result > 0 && __waffle_fork_longjmp) __waffle_fork_longjmp();

  // A handler may query or replace the action, or jump out. Publish the
  // interrupted call's result before giving the kernel a chance to run it.
  if (result >= 0 && old) *old = reported;
  int rc = result < 0 ? fail(result) : 0;
  __waffle_signal_defer_exit();
  return rc;
}

extern __typeof(__sigaction) sigaction
    __attribute__((__weak__, __alias__("__sigaction")));
