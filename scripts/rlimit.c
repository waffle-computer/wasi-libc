// getrlimit, setrlimit, prlimit and sysconf(_SC_OPEN_MAX) over the
// __waffle_prlimit_hook that waffle-process.o defines.
// - Without the hook every call fails with ENOSYS, and sysconf(_SC_OPEN_MAX)
//   and sysconf(_SC_CHILD_MAX) report an indeterminate -1 with errno left
//   alone.
// - With -DFAKE_HOOK the program defines the hook itself, keeping one table
//   as the kernel would, and checks that a negative result becomes errno, that
//   RLIMIT_STACK reports at most the linked stack, that sysconf reads the
//   NOFILE soft limit, and that getrlimit64 and prlimit64 name the same calls.
// Wasmtime has no runtime_proc, so the run guest imports nothing from it.
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <unistd.h>

static void expect(int ok, const char *what) {
  if (ok)
    return;
  printf("FAIL: %s (errno %d)\n", what, errno);
  exit(1);
}

#ifdef FAKE_HOOK
#define SELF 42
#define OPEN_FILES 4096
// Larger than any stack wasm-ld links by default.
#define LARGE_STACK (1ull << 40)

extern unsigned char __stack_high;
extern unsigned char __stack_low;

static struct rlimit table[RLIM_NLIMITS];
static int calls;

int __waffle_prlimit_hook(pid_t pid, int resource, const struct rlimit *next,
                          struct rlimit *old) {
  calls++;
  if (resource < 0 || resource >= RLIM_NLIMITS)
    return -EINVAL;
  if (pid != 0 && pid != SELF)
    return -EPERM;
  struct rlimit previous = table[resource];
  if (next && next->rlim_max > previous.rlim_max)
    return -EPERM;
  if (next)
    table[resource] = *next;
  if (old)
    *old = previous;
  return 0;
}

static void check_hook(void) {
  for (int resource = 0; resource < RLIM_NLIMITS; resource++)
    table[resource] = (struct rlimit){RLIM_INFINITY, RLIM_INFINITY};
  table[RLIMIT_NOFILE] = (struct rlimit){OPEN_FILES, OPEN_FILES};

  struct rlimit limit;
  expect(getrlimit(RLIMIT_NOFILE, &limit) == 0, "getrlimit NOFILE");
  expect(limit.rlim_cur == OPEN_FILES && limit.rlim_max == OPEN_FILES, "NOFILE value");
  expect(sysconf(_SC_OPEN_MAX) == OPEN_FILES, "sysconf(_SC_OPEN_MAX)");
  limit.rlim_cur = 64;
  expect(setrlimit(RLIMIT_NOFILE, &limit) == 0, "setrlimit NOFILE");
  expect(sysconf(_SC_OPEN_MAX) == 64, "sysconf follows the soft limit");
  expect(sysconf(_SC_CHILD_MAX) == -1, "sysconf(_SC_CHILD_MAX)");

  limit.rlim_max = OPEN_FILES + 1;
  errno = 0;
  expect(setrlimit(RLIMIT_NOFILE, &limit) == -1 && errno == EPERM, "raise hard limit");
  errno = 0;
  expect(getrlimit(RLIM_NLIMITS, &limit) == -1 && errno == EINVAL, "unknown resource");
  errno = 0;
  expect(prlimit(SELF + 1, RLIMIT_CORE, NULL, &limit) == -1 && errno == EPERM, "other pid");

  struct rlimit next = {0, 0}, old;
  expect(prlimit(SELF, RLIMIT_CORE, &next, &old) == 0, "prlimit CORE");
  expect(old.rlim_cur == RLIM_INFINITY && old.rlim_max == RLIM_INFINITY, "old CORE");
  expect(getrlimit64(RLIMIT_CORE, &old) == 0 && old.rlim_max == 0, "getrlimit64");
  expect(prlimit64(0, RLIMIT_CORE, NULL, &old) == 0 && old.rlim_cur == 0, "prlimit64");

  rlim_t linked = (rlim_t)(&__stack_high - &__stack_low);
  expect(linked > 0, "linked stack size");
  expect(getrlimit(RLIMIT_STACK, &limit) == 0, "getrlimit STACK");
  expect(limit.rlim_cur == linked && limit.rlim_max == linked, "STACK is the linked size");
  next = (struct rlimit){linked / 2, LARGE_STACK};
  expect(setrlimit(RLIMIT_STACK, &next) == 0, "setrlimit STACK");
  expect(getrlimit(RLIMIT_STACK, &limit) == 0, "getrlimit STACK again");
  expect(limit.rlim_cur == linked / 2 && limit.rlim_max == linked, "STACK below the linked size");
  expect(calls == 13, "every call reached the hook once");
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
