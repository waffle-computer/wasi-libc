// Signal mask, pending, raise, sigqueue, sigsuspend and pause over
// Waffle's runtime_proc imports.
//
// Kept separate from waffle-signal.c / waffle-signal-dispatch.c so programs
// that only inspect or modify signal masks or call raise() never pull the
// exported __waffle_signal_dispatch thunk or runtime_proc.claim_signal.

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_fork.h>
#include <wasi/waffle_reserved_signals.h>
#include <wasi/waffle_signal_modes.h>

#define WAFFLE_IMPORT(name) \
  __attribute__((__import_module__("runtime_proc"), __import_name__(#name)))

WAFFLE_IMPORT(signal) int __waffle_runtime_signal(int signal, int mode);
WAFFLE_IMPORT(signal_mask)
int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old);
WAFFLE_IMPORT(signal_pending) int __waffle_runtime_signal_pending(uint64_t *set);
WAFFLE_IMPORT(sigsuspend)
int __waffle_runtime_sigsuspend(const uint64_t *mask, uint32_t mask_len);
WAFFLE_IMPORT(sigqueue) int __waffle_runtime_sigqueue(int pid, int signal, int value);

// Pull waffle-abort.o whenever a program links any signal operation so abort()
// resolves __waffle_abort even without waffle-process.o.
extern void __waffle_abort(void);
static void (*const __waffle_signal_ops_abort_link)(void) = __waffle_abort;

static void keep_abort_linked(void) {
  (void)*(void (*const volatile *)(void))&__waffle_signal_ops_abort_link;
}

static int fail(int result) {
  if (result >= 0) return result;
  errno = -result;
  return -1;
}

static int check_fork_landing(int rc) {
  if (rc > 0 && __waffle_fork_longjmp) __waffle_fork_longjmp();
  return rc;
}

#ifdef _REENTRANT
// Defined with pthread_kill, so raise links it on the threads target.
__attribute__((__visibility__("hidden"))) int __waffle_raise_on_thread(int sig);
#endif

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

int sigpending(sigset_t *set) {
  if (!set) {
    errno = EFAULT;
    return -1;
  }
  uint64_t bits = 0;
  int result = __waffle_runtime_signal_pending(&bits);
  if (result < 0) return fail(result);
  __waffle_store_application_sigset(set, bits);
  return 0;
}

static int reject_signal(void) {
  errno = EINVAL;
  return -1;
}

// raise() for a caller that is the main image, such as the only thread of a
// fork child. kill() calls it so it does not pull thread routing in.
__attribute__((__visibility__("hidden"))) int __waffle_raise_main(int sig) {
  keep_abort_linked();
  if (!__waffle_application_signal(sig)) return reject_signal();
  // A terminating default ends the process inside the call; a handled signal
  // is dispatched synchronously by the host before returning.
  int result = check_fork_landing(__waffle_runtime_signal(sig, RP_SIGNAL_RAISE));
  return result < 0 ? fail(result) : 0;
}

int raise(int sig) {
#ifdef _REENTRANT
  if (!__waffle_application_signal(sig)) return reject_signal();
  int thread_result = __waffle_raise_on_thread(sig);
  if (thread_result == 0) return 0;
  if (thread_result != WAFFLE_RAISE_MAIN_THREAD) {
    errno = thread_result;
    return -1;
  }
#endif
  return __waffle_raise_main(sig);
}

// The kernel takes kill's permission check, records the sender itself and
// refuses pid <= 0 with ESRCH, as Linux rt_sigqueueinfo names no group. A
// handled signal sent to the caller runs before the call returns.
int sigqueue(pid_t pid, int sig, const union sigval value) {
  keep_abort_linked();
  int result = check_fork_landing(__waffle_runtime_sigqueue(pid, sig, value.sival_int));
  return result < 0 ? fail(result) : 0;
}

// The block of the sigsuspend and pause cancellation points. It returns once
// a handler has run, and SIGCANCEL counts as one inside a point.
static int suspend_point(const uint64_t *mask, uint32_t mask_len) {
  int outer = __waffle_cancel_point_enter();
  int result =
      WAFFLE_CANCEL_WINDOW(-EINTR, __waffle_runtime_sigsuspend(mask, mask_len));
  result = check_fork_landing(result);
  return __waffle_cancel_point_finish(outer,
                                      fail(result < 0 ? result : -EINTR));
}

int sigsuspend(const sigset_t *mask) {
  if (!mask) {
    errno = EFAULT;
    return -1;
  }
  uint64_t bits = __waffle_application_sigset(mask);
  return suspend_point(&bits, (uint32_t)sizeof bits);
}

int pause(void) { return suspend_point(0, 0u); }

void __waffle_sigsetjmp_save(unsigned long *fl, unsigned long *ss,
                             unsigned long ss_size, int savemask) {
  *fl = 0ul;
  if (savemask == 0) return;
  uint64_t current = 0;
  if (__waffle_runtime_signal_mask(SIG_SETMASK, 0, &current) < 0) return;
  current &= ~WAFFLE_RESERVED_SIGNAL_BITS;
  memset(ss, 0, (size_t)ss_size);
  memcpy(ss, &current, sizeof current);
  *fl = 1ul;
}

int __waffle_sigsetjmp_restore(const unsigned long *fl, const unsigned long *ss,
                               int rc) {
  if (rc != 0 && *fl != 0) {
    uint64_t saved = 0;
    memcpy(&saved, ss, sizeof saved);
    saved &= ~WAFFLE_RESERVED_SIGNAL_BITS;
    check_fork_landing(__waffle_runtime_signal_mask(SIG_SETMASK, &saved, 0));
  }
  return rc;
}
