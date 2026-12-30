#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle_rlimit.c is only built for WASI preview 1"
#endif
// getrlimit, setrlimit and prlimit over the Waffle profile's
// runtime_proc.prlimit, which keeps the limits of the calling process. Without
// waffle-process.o they fail with ENOSYS: a plain host has no limits to report.
#define _GNU_SOURCE
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/resource.h>
#define __WAFFLE_VFORK_STATE_DEFINED
#include <wasi/waffle_vfork.h>

// waffle-process.o's hook: 0 or a negative errno.
__attribute__((__weak__)) int __waffle_prlimit_hook(pid_t pid, int resource,
                                                    const struct rlimit *next,
                                                    struct rlimit *old);

// wasm-ld's bounds of the main thread's stack, fixed when the program is linked.
__attribute__((__weak__)) extern unsigned char __stack_high;
__attribute__((__weak__)) extern unsigned char __stack_low;

// How far this image lowered its stack limits below the linked size: the soft
// limit's drop in the high half, the hard limit's in the low half. Zero at start.
uint64_t __waffle_stack_drops;

#define SOFT_DROP_SHIFT 32

_Static_assert(sizeof(uintptr_t) == sizeof(uint32_t),
               "a stack size fits half of __waffle_stack_drops");

// The linked stack's size, or 0 when this link does not say.
static uint32_t linked_stack(void) {
  if (!&__stack_high)
    return 0;
  return (uintptr_t)&__stack_high - (uintptr_t)&__stack_low;
}

// RLIMIT_STACK, by prlimit's rules. On Linux the limit sizes the stack an exec
// creates. Here the linker fixes it, so both limits start at the linked size and
// belong to the image: a fork copies them with its memory, vfork puts the
// parent's back, and a spawned or exec'd program starts from its own. The kernel
// never stores them, since a child linked with a larger stack would inherit a
// limit that is not its own.
// One compare-and-swap replaces both: a fork child may call setrlimit, and a
// lock held by another thread at the fork would never be released there.
static int stack_limit(uint32_t linked, const struct rlimit *next,
                       struct rlimit *old) {
  uint64_t drops = __atomic_load_n(&__waffle_stack_drops, __ATOMIC_SEQ_CST);
  struct rlimit current;
  uint64_t lowered;
  do {
    current.rlim_cur = linked - (uint32_t)(drops >> SOFT_DROP_SHIFT);
    current.rlim_max = linked - (uint32_t)drops;
    if (!next)
      break;
    if (next->rlim_cur > next->rlim_max)
      return -EINVAL;
    if (next->rlim_max > current.rlim_max)
      return -EPERM;
    lowered = (linked - next->rlim_cur) << SOFT_DROP_SHIFT |
              (linked - next->rlim_max);
  } while (!__atomic_compare_exchange_n(&__waffle_stack_drops, &drops, lowered, 0,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
  if (old)
    *old = current;
  return 0;
}

static int exchange_limit(pid_t pid, int resource, const struct rlimit *next,
                          struct rlimit *old) {
  uint32_t linked = resource == RLIMIT_STACK ? linked_stack() : 0;
  if (!linked)
    return __waffle_prlimit_hook(pid, resource, next, old);
  // The kernel only checks that pid names the caller.
  int result = __waffle_prlimit_hook(pid, resource, NULL, NULL);
  return result < 0 ? result : stack_limit(linked, next, old);
}

int prlimit(pid_t pid, int resource, const struct rlimit *next,
            struct rlimit *old) {
  if (!__waffle_prlimit_hook) {
    errno = ENOSYS;
    return -1;
  }
  int result = exchange_limit(pid, resource, next, old);
  if (result < 0) {
    errno = -result;
    return -1;
  }
  return 0;
}

int getrlimit(int resource, struct rlimit *limit) {
  return prlimit(0, resource, NULL, limit);
}

int setrlimit(int resource, const struct rlimit *limit) {
  return prlimit(0, resource, limit, NULL);
}
