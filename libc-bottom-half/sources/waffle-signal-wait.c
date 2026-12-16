// Synchronous signal waits (sigtimedwait, sigwaitinfo, sigwait) over
// Waffle's runtime_proc.sigtimedwait import.
//
// Kept in its own archive member so programs that never call sigtimedwait,
// sigwaitinfo or sigwait never pull runtime_proc.sigtimedwait into their
// imports.

#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_fork.h>
#include <wasi/waffle_posix.h>
#include <wasi/waffle_reserved_signals.h>
#include <wasi/waffle_siginfo_decode.h>

#define WAFFLE_IMPORT(name) \
  __attribute__((__import_module__("runtime_proc"), __import_name__(#name)))

#define NSEC_PER_SEC 1000000000L

struct waffle_raw_timespec {
  int64_t tv_sec;
  int32_t tv_nsec;
  int32_t pad;
};

_Static_assert(sizeof(struct waffle_raw_timespec) == 16,
               "waffle_raw_timespec must be 16 bytes");

WAFFLE_IMPORT(sigtimedwait)
int32_t __waffle_runtime_sigtimedwait(
    const uint64_t *set,
    int32_t *out_signo,
    struct waffle_raw_siginfo *out_info,
    const struct waffle_raw_timespec *timeout);

// Pull waffle-abort.o whenever a program links sigtimedwait/sigwaitinfo/sigwait
// so abort() resolves __waffle_abort even without waffle-process.o.
extern void __waffle_abort(void);
static void (*const __waffle_signal_wait_abort_link)(void) = __waffle_abort;

static void keep_abort_linked(void) {
  (void)*(void (*const volatile *)(void))&__waffle_signal_wait_abort_link;
}

static int32_t check_fork_landing(int32_t rc) {
  if (rc > 0 && __waffle_fork_longjmp) __waffle_fork_longjmp();
  return rc;
}

// The wait set of sigtimedwait, sigwaitinfo and sigwait, and the masks of
// epoll_pwait and signalfd. Reserved signals never reach the host.
__attribute__((__visibility__("hidden"))) uint64_t
__waffle_pack_sigset(const sigset_t *set) {
  return __waffle_application_sigset(set);
}

static int pack_timeout(const struct timespec *timeout,
                        struct waffle_raw_timespec *out) {
  if (timeout->tv_sec < 0 || timeout->tv_nsec < 0 ||
      timeout->tv_nsec >= NSEC_PER_SEC) {
    errno = EINVAL;
    return -1;
  }
  out->tv_sec = (int64_t)timeout->tv_sec;
  out->tv_nsec = (int32_t)timeout->tv_nsec;
  out->pad = 0;
  return 0;
}

static int sigtimedwait_point(const sigset_t *restrict set,
                              siginfo_t *restrict info,
                              const struct timespec *restrict timeout) {
  if (!set) {
    errno = EFAULT;
    return -1;
  }
  struct waffle_raw_timespec raw_ts;
  if (timeout && pack_timeout(timeout, &raw_ts) < 0) return -1;

  uint64_t bits = __waffle_pack_sigset(set);
  int32_t signo = 0;
  struct waffle_raw_siginfo raw_info;
  memset(&raw_info, 0, sizeof raw_info);

  struct waffle_raw_siginfo *out_info = info ? &raw_info : NULL;
  const struct waffle_raw_timespec *out_timeout = timeout ? &raw_ts : NULL;
  int32_t rc = WAFFLE_CANCEL_WINDOW(
      -EINTR,
      __waffle_runtime_sigtimedwait(&bits, &signo, out_info, out_timeout));
  rc = check_fork_landing(rc);
  if (rc != 0) {
    errno = rc < 0 ? -rc : ENOSYS;
    return -1;
  }
  if (info) __waffle_siginfo_from_raw(info, (int)signo, &raw_info);
  return (int)signo;
}

// sigwait and sigwaitinfo are points through this one.
int sigtimedwait(const sigset_t *restrict set, siginfo_t *restrict info,
                 const struct timespec *restrict timeout) {
  keep_abort_linked();
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      sigtimedwait_point(set, info, timeout));
}

int sigwaitinfo(const sigset_t *restrict set, siginfo_t *restrict info) {
  return sigtimedwait(set, info, NULL);
}

int sigwait(const sigset_t *restrict set, int *restrict sig) {
  keep_abort_linked();
  if (!set || !sig) return EINVAL;
  int saved_errno = errno;
  for (;;) {
    int signo = sigtimedwait(set, NULL, NULL);
    if (signo > 0) {
      *sig = signo;
      errno = saved_errno;
      return 0;
    }
    int err = errno;
    if (err == EINTR) continue;
    errno = saved_errno;
    return err > 0 ? err : EINVAL;
  }
}
