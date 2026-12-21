// Cooperative idle sleep hooks for Waffle's opt-in shell sleep profile
// (waffle-idle-sleep.o).
//
// Linking this object resolves libc.a's weak hidden __waffle_sleep_read_hook
// and __waffle_sleep_poll_hook symbols, routing __read_nocancel,
// __readv_nocancel (including musl __stdio_read), and ppoll_impl through
// runtime_proc.sleep_read and runtime_proc.sleep_ppoll. When either import
// returns __WAFFLE_SLEEP_YIELD_RC (-2048), the hook reserves sleep, unwinds
// inline through wafflify.suspend on the shared __waffle_fork_arena, calls
// runtime_proc.sleep_resume on wakeup or in-place abort, and retries without
// modifying errno.

#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-idle-sleep.c is only built for WASI preview 1"
#endif

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#define __WAFFLE_CONTINUATION_ARENA_WEAK
#define __WAFFLE_SLEEP_HOOKS_DEFINED
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_continuation_arena.h>
#include <wasi/waffle_fork.h>

#define RUNTIME_PROC(name) \
  __attribute__((__import_module__("runtime_proc"), __import_name__(name)))

RUNTIME_PROC("sleep_read")
extern int32_t __waffle_rp_sleep_read(int32_t fd, const __wasi_iovec_t *iovs,
                                      size_t iovcnt, size_t *nread);
RUNTIME_PROC("sleep_ppoll")
extern int32_t __waffle_rp_sleep_ppoll(const __wasi_subscription_t *in,
                                       __wasi_event_t *out,
                                       size_t nsubscriptions, size_t *nevents,
                                       const uint64_t *sigmask);
RUNTIME_PROC("sleep_reserve")
extern int32_t __waffle_rp_sleep_reserve(void *arena, size_t len);
RUNTIME_PROC("sleep_resume")
extern int32_t __waffle_rp_sleep_resume(void);

// Weak fallback definition so waffle-idle-sleep.o links standalone. When linked
// with waffle-continuation-fork.o, its strong definition wins and both share
// one arena buffer.
__attribute__((__weak__, __visibility__("hidden"),
               __aligned__(WAFFLE_FORK_ARENA_ALIGN)))
uint8_t __waffle_fork_arena[WAFFLE_FORK_ARENA_BYTES];

// Keep reserve-to-suspend strictly inline inside each hook frame so no extra
// Wasm call frame sits between runtime_proc.sleep_reserve and wafflify.suspend.
static inline __attribute__((__always_inline__)) void
waffle_idle_sleep_yield(void) {
  if (__waffle_rp_sleep_reserve(__waffle_fork_arena,
                                sizeof(__waffle_fork_arena)) != 0)
    return;
  if (__wafflify_suspend((int32_t)(uintptr_t)__waffle_fork_arena,
                         (int32_t)sizeof(__waffle_fork_arena)) !=
      WAFFLIFY_RESUMED)
    __builtin_trap();
  (void)__waffle_rp_sleep_resume();
}

static inline __attribute__((__always_inline__)) __wasi_errno_t
normalize_signed_errno(int32_t rc) {
  if (rc == 0)
    return __WASI_ERRNO_SUCCESS;
  if (rc > 0)
    return __WASI_ERRNO_INVAL;
  uint32_t mag = 0u - (uint32_t)rc;
  return mag <= UINT16_MAX ? (__wasi_errno_t)mag : __WASI_ERRNO_INVAL;
}

static __wasi_errno_t handle_fork_landing(void) {
  // A fork child's exec or exit landed the parent here.
  if (__waffle_fork_longjmp)
    __waffle_fork_longjmp();
  return __WASI_ERRNO_NOSYS;
}

// Keep each single-attempt WAFFLE_CANCEL_WINDOW in a loop-free noinline helper
// so LLVM cannot hoist __waffle_cancel_requested above the retry loop header
// (where Wafflify inserts an interrupt checkpoint). Each helper returns before
// sleep_reserve so reserve -> suspend -> resume remains inline in both hooks.
static __attribute__((__noinline__)) int32_t
waffle_sleep_read_once(int fd, const __wasi_iovec_t *iovs, size_t iovcnt,
                       size_t *nread) {
  return WAFFLE_CANCEL_WINDOW(
      -EINTR, __waffle_rp_sleep_read((int32_t)fd, iovs, iovcnt, nread));
}

static __attribute__((__noinline__)) int32_t
waffle_sleep_ppoll_once(const __wasi_subscription_t *in, __wasi_event_t *out,
                        size_t nsubscriptions, size_t *nevents,
                        const uint64_t *sigmask) {
  return WAFFLE_CANCEL_WINDOW(
      -EINTR,
      __waffle_rp_sleep_ppoll(in, out, nsubscriptions, nevents, sigmask));
}

__wasi_errno_t __waffle_sleep_read_hook(int fd, const __wasi_iovec_t *iovs,
                                        size_t iovcnt, size_t *nread) {
  for (;;) {
    int32_t rc = waffle_sleep_read_once(fd, iovs, iovcnt, nread);
    if (rc == __WAFFLE_SLEEP_YIELD_RC) {
      waffle_idle_sleep_yield();
      continue;
    }
    return normalize_signed_errno(rc);
  }
}

__wasi_errno_t __waffle_sleep_poll_hook(const __wasi_subscription_t *in,
                                        __wasi_event_t *out,
                                        size_t nsubscriptions, size_t *nevents,
                                        const uint64_t *sigmask) {
  for (;;) {
    int32_t rc =
        waffle_sleep_ppoll_once(in, out, nsubscriptions, nevents, sigmask);
    if (rc > 0)
      return handle_fork_landing();
    if (rc == __WAFFLE_SLEEP_YIELD_RC) {
      waffle_idle_sleep_yield();
      continue;
    }
    return normalize_signed_errno(rc);
  }
}
