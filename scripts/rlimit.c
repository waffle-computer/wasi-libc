// getrlimit, setrlimit, prlimit, sysconf(_SC_OPEN_MAX) and
// sysconf(_SC_CHILD_MAX) over the __waffle_prlimit_hook that waffle-process.o
// defines.
// - Without the hook every call fails with ENOSYS, and sysconf(_SC_OPEN_MAX)
//   and sysconf(_SC_CHILD_MAX) report an indeterminate -1 with errno left
//   alone.
// - With -DFAKE_HOOK the program defines the hook itself, keeping one table
//   as the kernel would, and checks that a negative result becomes errno, that
//   RLIMIT_STACK starts at the linked stack, never rises above it and never
//   reaches the kernel's table, that sysconf reads the NOFILE and NPROC soft
//   limits, and that the 64-bit names are the same calls.
// Wasmtime has no runtime_proc, so the run guest imports nothing from it.
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <unistd.h>

// The record runtime_proc.prlimit reads and writes: Linux's struct rlimit64.
_Static_assert(sizeof(struct rlimit) == 16, "struct rlimit size");
_Static_assert(offsetof(struct rlimit, rlim_cur) == 0, "rlim_cur offset");
_Static_assert(offsetof(struct rlimit, rlim_max) == 8, "rlim_max offset");
_Static_assert(sizeof(rlim_t) == 8 && (rlim_t)-1 > 0, "rlim_t is a u64");

static void expect(int ok, const char *what) {
  if (ok)
    return;
  printf("FAIL: %s (errno %d)\n", what, errno);
  exit(1);
}

#ifdef FAKE_HOOK
#define SELF 42
#define OPEN_FILES 4096
#define PROCESSES 512
#define LARGE_STACK (8ull << 20)
// What the kernel's table holds for RLIMIT_STACK: less than any linked stack, as
// a program that stored its own limit there would leave its child.
#define INHERITED_STACK 4096

extern unsigned char __stack_high;
extern unsigned char __stack_low;

static struct rlimit table[RLIM_NLIMITS];

int __waffle_prlimit_hook(pid_t pid, int resource, const struct rlimit *next,
                          struct rlimit *old) {
  if (resource < 0 || resource >= RLIM_NLIMITS)
    return -EINVAL;
  if (pid != 0 && pid != SELF)
    return -EPERM;
  struct rlimit previous = table[resource];
  if (next && next->rlim_cur > next->rlim_max)
    return -EINVAL;
  if (next && next->rlim_max > previous.rlim_max)
    return -EPERM;
  if (next)
    table[resource] = *next;
  if (old)
    *old = previous;
  return 0;
}

static int is(struct rlimit limit, rlim_t soft, rlim_t hard) {
  return limit.rlim_cur == soft && limit.rlim_max == hard;
}

static void expect_stack(rlim_t soft, rlim_t hard, const char *what) {
  struct rlimit limit;
  expect(getrlimit(RLIMIT_STACK, &limit) == 0 && is(limit, soft, hard), what);
}

static void refuse_stack(rlim_t soft, rlim_t hard, int error, const char *what) {
  struct rlimit before, after, next = {soft, hard};
  expect(getrlimit(RLIMIT_STACK, &before) == 0, "getrlimit STACK before");
  errno = 0;
  expect(setrlimit(RLIMIT_STACK, &next) == -1 && errno == error, what);
  expect(getrlimit(RLIMIT_STACK, &after) == 0, "getrlimit STACK after");
  expect(is(after, before.rlim_cur, before.rlim_max), "a refused STACK change did nothing");
}

static void check_stack(void) {
  rlim_t linked = (uintptr_t)&__stack_high - (uintptr_t)&__stack_low;
  struct rlimit limit, old;
#ifdef EXPECTED_STACK
  expect(linked == EXPECTED_STACK, "linked stack size");
#endif
  expect_stack(linked, linked, "STACK starts at the linked size");

  // Before any successful write, which would lower a stored hard limit.
  refuse_stack(linked + LARGE_STACK, linked + LARGE_STACK, EPERM, "STACK above the linked size");
  refuse_stack(linked, RLIM_INFINITY, EPERM, "unlimited hard STACK");
  refuse_stack(linked + LARGE_STACK, linked, EINVAL, "soft STACK above hard");

  // Read, write back, read again.
  expect(getrlimit(RLIMIT_STACK, &limit) == 0, "getrlimit STACK");
  expect(setrlimit(RLIMIT_STACK, &limit) == 0, "write STACK back");
  expect_stack(linked, linked, "STACK survives its own value");

  errno = 0;
  expect(prlimit(SELF + 1, RLIMIT_STACK, &limit, &old) == -1 && errno == EPERM, "other pid STACK");

  limit = (struct rlimit){linked / 2, linked};
  expect(prlimit(SELF, RLIMIT_STACK, &limit, &old) == 0, "lower soft STACK");
  expect(is(old, linked, linked), "old STACK");
  expect_stack(linked / 2, linked, "lowered soft STACK");
  limit = (struct rlimit){linked, linked};
  expect(prlimit(0, RLIMIT_STACK, &limit, &limit) == 0, "raise soft STACK in place");
  expect(is(limit, linked / 2, linked), "old STACK over the new one");
  limit = (struct rlimit){0, linked / 2};
  expect(setrlimit64(RLIMIT_STACK, &limit) == 0, "lower hard STACK");
  expect_stack(0, linked / 2, "lowered hard STACK");
  refuse_stack(0, linked, EPERM, "raise a lowered hard STACK");

  expect(is(table[RLIMIT_STACK], INHERITED_STACK, INHERITED_STACK), "kernel's STACK untouched");
}

static void check_open_max(void) {
  table[RLIMIT_NOFILE] = (struct rlimit){RLIM_INFINITY, RLIM_INFINITY};
  errno = EAGAIN;
  expect(sysconf(_SC_OPEN_MAX) == -1 && errno == EAGAIN, "unlimited sysconf(_SC_OPEN_MAX)");
  table[RLIMIT_NOFILE].rlim_cur = (rlim_t)LONG_MAX + 1;
  expect(sysconf(_SC_OPEN_MAX) == LONG_MAX, "sysconf(_SC_OPEN_MAX) above LONG_MAX");
}

static void check_hook(void) {
  for (int resource = 0; resource < RLIM_NLIMITS; resource++)
    table[resource] = (struct rlimit){RLIM_INFINITY, RLIM_INFINITY};
  table[RLIMIT_NOFILE] = (struct rlimit){OPEN_FILES, OPEN_FILES};
  table[RLIMIT_NPROC] = (struct rlimit){PROCESSES, 2 * PROCESSES};
  table[RLIMIT_STACK] = (struct rlimit){INHERITED_STACK, INHERITED_STACK};

  struct rlimit limit;
  expect(getrlimit(RLIMIT_NOFILE, &limit) == 0, "getrlimit NOFILE");
  expect(limit.rlim_cur == OPEN_FILES && limit.rlim_max == OPEN_FILES, "NOFILE value");
  expect(sysconf(_SC_OPEN_MAX) == OPEN_FILES, "sysconf(_SC_OPEN_MAX)");
  limit.rlim_cur = 64;
  expect(setrlimit(RLIMIT_NOFILE, &limit) == 0, "setrlimit NOFILE");
  expect(sysconf(_SC_OPEN_MAX) == 64, "sysconf follows the soft limit");
  expect(sysconf(_SC_CHILD_MAX) == PROCESSES, "sysconf(_SC_CHILD_MAX)");

  limit.rlim_max = OPEN_FILES + 1;
  errno = 0;
  expect(setrlimit(RLIMIT_NOFILE, &limit) == -1 && errno == EPERM, "raise hard limit");
  limit = (struct rlimit){65, 64};
  errno = 0;
  expect(setrlimit64(RLIMIT_NOFILE, &limit) == -1 && errno == EINVAL, "soft above hard limit");
  errno = 0;
  expect(getrlimit(RLIM_NLIMITS, &limit) == -1 && errno == EINVAL, "unknown resource");
  errno = 0;
  expect(prlimit(SELF + 1, RLIMIT_CORE, NULL, &limit) == -1 && errno == EPERM, "other pid");

  struct rlimit next = {1, 2}, old;
  expect(prlimit(SELF, RLIMIT_CORE, &next, &old) == 0, "prlimit CORE");
  expect(is(old, RLIM_INFINITY, RLIM_INFINITY), "old CORE");
  next.rlim_cur = 0;
  expect(setrlimit64(RLIMIT_CORE, &next) == 0, "setrlimit64");
  expect(getrlimit64(RLIMIT_CORE, &old) == 0 && is(old, 0, 2), "getrlimit64");
  expect(prlimit64(0, RLIMIT_CORE, NULL, &old) == 0 && is(old, 0, 2), "prlimit64");

  check_stack();
  check_open_max();
}
#else
static void check_stock(void) {
  struct rlimit limit;
  errno = 0;
  expect(getrlimit(RLIMIT_NOFILE, &limit) == -1 && errno == ENOSYS, "stock getrlimit");
  errno = 0;
  expect(setrlimit(RLIMIT_NOFILE, &limit) == -1 && errno == ENOSYS, "stock setrlimit");
  errno = 0;
  expect(prlimit(0, RLIMIT_CORE, NULL, &limit) == -1 && errno == ENOSYS, "stock prlimit");
  errno = EAGAIN;
  expect(sysconf(_SC_OPEN_MAX) == -1 && errno == EAGAIN, "stock sysconf(_SC_OPEN_MAX)");
  expect(sysconf(_SC_CHILD_MAX) == -1 && errno == EAGAIN, "stock sysconf(_SC_CHILD_MAX)");
}
#endif

int main(void) {
#ifdef FAKE_HOOK
  check_hook();
#else
  check_stock();
#endif
  puts("rlimit ok");
  return 0;
}
