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
#include <wasi/waffle_fork.h>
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

static int valid_signal(int sig) {
  return sig >= 1 && sig < _NSIG && (sig < 32 || sig > 33);
}

static uint64_t low_bits(const sigset_t *set) {
  uint64_t bits;
  memcpy(&bits, set, sizeof bits);
  return bits;
}

static void store_bits(sigset_t *set, uint64_t bits) {
  memset(set, 0, sizeof *set);
  memcpy(set, &bits, sizeof bits);
}

int pthread_sigmask(int how, const sigset_t *restrict set, sigset_t *restrict old) {
  keep_abort_linked();
  if (set && how != SIG_BLOCK && how != SIG_UNBLOCK && how != SIG_SETMASK) return EINVAL;
  uint64_t bits = set ? low_bits(set) : 0;
  uint64_t previous = 0;
  // The host dispatches any newly unblocked handled signals before returning.
  int result = check_fork_landing(__waffle_runtime_signal_mask(how, set ? &bits : 0, &previous));
  if (result < 0) return -result;
  if (old) store_bits(old, previous);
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
  store_bits(set, bits);
  return 0;
}

int raise(int sig) {
  keep_abort_linked();
  if (!valid_signal(sig)) {
    errno = EINVAL;
    return -1;
  }
  // A terminating default ends the process inside the call; a handled signal
  // is dispatched synchronously by the host before returning.
  int result = check_fork_landing(__waffle_runtime_signal(sig, RP_SIGNAL_RAISE));
  return result < 0 ? fail(result) : 0;
}

// The kernel takes kill's permission check, records the sender itself and
// refuses pid <= 0 with ESRCH, as Linux rt_sigqueueinfo names no group. A
// handled signal sent to the caller runs before the call returns.
int sigqueue(pid_t pid, int sig, const union sigval value) {
  keep_abort_linked();
  int result = check_fork_landing(__waffle_runtime_sigqueue(pid, sig, value.sival_int));
  return result < 0 ? fail(result) : 0;
}

int sigsuspend(const sigset_t *mask) {
  if (!mask) {
    errno = EFAULT;
    return -1;
  }
  uint64_t bits = low_bits(mask);
  int result = check_fork_landing(__waffle_runtime_sigsuspend(&bits, (uint32_t)sizeof bits));
  return fail(result < 0 ? result : -EINTR);
}

int pause(void) {
  int result = check_fork_landing(__waffle_runtime_sigsuspend(0, 0u));
  return fail(result < 0 ? result : -EINTR);
}

void __waffle_sigsetjmp_save(unsigned long *fl, unsigned long *ss,
                             unsigned long ss_size, int savemask) {
  *fl = 0ul;
  if (savemask == 0) return;
  uint64_t current = 0;
  if (__waffle_runtime_signal_mask(SIG_SETMASK, 0, &current) < 0) return;
  memset(ss, 0, (size_t)ss_size);
  memcpy(ss, &current, sizeof current);
  *fl = 1ul;
}

int __waffle_sigsetjmp_restore(const unsigned long *fl, const unsigned long *ss,
                               int rc) {
  if (rc != 0 && *fl != 0) {
    uint64_t saved = 0;
    memcpy(&saved, ss, sizeof saved);
    check_fork_landing(__waffle_runtime_signal_mask(SIG_SETMASK, &saved, 0));
  }
  return rc;
}
