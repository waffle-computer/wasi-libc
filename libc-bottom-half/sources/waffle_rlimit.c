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
#include <sys/resource.h>

// waffle-process.o's hook: 0 or a negative errno.
__attribute__((__weak__)) int __waffle_prlimit_hook(pid_t pid, int resource,
                                                    const struct rlimit *next,
                                                    struct rlimit *old);

// wasm-ld's bounds of the main thread's stack, fixed when the program is linked.
__attribute__((__weak__)) extern unsigned char __stack_high;
__attribute__((__weak__)) extern unsigned char __stack_low;

// A Wasm stack cannot grow, so RLIMIT_STACK reports at most the linked size,
// which only libc can see.
static void clamp_stack(struct rlimit *limit) {
  if (!&__stack_high)
    return;
  rlim_t linked = (rlim_t)(&__stack_high - &__stack_low);
  if (limit->rlim_cur > linked)
    limit->rlim_cur = linked;
  if (limit->rlim_max > linked)
    limit->rlim_max = linked;
}

int prlimit(pid_t pid, int resource, const struct rlimit *next,
            struct rlimit *old) {
  if (!__waffle_prlimit_hook) {
    errno = ENOSYS;
    return -1;
  }
  int result = __waffle_prlimit_hook(pid, resource, next, old);
  if (result < 0) {
    errno = -result;
    return -1;
  }
  if (old && resource == RLIMIT_STACK)
    clamp_stack(old);
  return 0;
}

int getrlimit(int resource, struct rlimit *limit) {
  return prlimit(0, resource, NULL, limit);
}

int setrlimit(int resource, const struct rlimit *limit) {
  return prlimit(0, resource, limit, NULL);
}
