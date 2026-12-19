// Thread scheduling calls and memalign, for scheduling.sh. Every expected value is native
// Linux's for an unprivileged thread, except where HOST_FIXED_POLICY marks the difference:
// Waffle refuses the two policies Linux would grant, because it cannot apply them.
// Built natively (cc -pthread), the same checks run against Linux.
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <unistd.h>
#ifdef __wasi__
#define HOST_FIXED_POLICY EPERM
#else
#define HOST_FIXED_POLICY 0
#endif

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      printf("line %d: %s (errno %d)\n", __LINE__, #condition, errno);         \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)

enum { UNKNOWN_POLICY = 99, UNUSED_POLICY = 4, UNTOUCHED = -9 };

static const struct {
  int policy, priority, error;
} cases[] = {
    {SCHED_OTHER, 0, 0},
    {SCHED_OTHER, 1, EINVAL},
    {SCHED_OTHER, -1, EINVAL},
    {SCHED_OTHER, 100, EINVAL},
    {SCHED_FIFO, 0, EINVAL},
    {SCHED_FIFO, 1, EPERM},
    {SCHED_FIFO, 99, EPERM},
    {SCHED_FIFO, 100, EINVAL},
    {SCHED_FIFO, -1, EINVAL},
    {SCHED_RR, 0, EINVAL},
    {SCHED_RR, 1, EPERM},
    {SCHED_RR, 99, EPERM},
    {SCHED_RR, 100, EINVAL},
    {SCHED_RR, -1, EINVAL},
    {SCHED_BATCH, 0, HOST_FIXED_POLICY},
    {SCHED_BATCH, 1, EINVAL},
    {SCHED_BATCH, 100, EINVAL},
    {SCHED_IDLE, 0, HOST_FIXED_POLICY},
    {SCHED_IDLE, 1, EINVAL},
    {SCHED_IDLE, 100, EINVAL},
    {SCHED_DEADLINE, 0, EINVAL},
    {SCHED_DEADLINE, 1, EINVAL},
    {SCHED_OTHER | SCHED_RESET_ON_FORK, 0, HOST_FIXED_POLICY},
    {SCHED_FIFO | SCHED_RESET_ON_FORK, 0, EINVAL},
    {SCHED_FIFO | SCHED_RESET_ON_FORK, 1, EPERM},
    {UNUSED_POLICY, 0, EINVAL},
    {UNUSED_POLICY, 1, EINVAL},
    {UNKNOWN_POLICY, 0, EINVAL},
    {UNKNOWN_POLICY, 1, EINVAL},
    {-1, 0, EINVAL},
    {-1, 1, EINVAL},
};
#define CASES (sizeof cases / sizeof *cases)

static void expect_sched(int policy) {
  struct sched_param param = {.sched_priority = UNTOUCHED};
  CHECK(sched_getscheduler(0) == policy);
  CHECK(sched_getparam(0, &param) == 0 && param.sched_priority == 0);
}

static void expect_current(int policy) {
  int reported = UNTOUCHED;
  struct sched_param param = {.sched_priority = UNTOUCHED};
  CHECK(pthread_getschedparam(pthread_self(), &reported, &param) == 0);
  CHECK(reported == policy && param.sched_priority == 0);
  expect_sched(policy);
}

// A refused change leaves the thread as it was; one that succeeds is reported back.
static void check_case(size_t i, int use_sched_call) {
  struct sched_param param = {.sched_priority = cases[i].priority};
  int expected = cases[i].error ? SCHED_OTHER : cases[i].policy;
  if (use_sched_call) {
    errno = EDOM;
    int result = sched_setscheduler(0, cases[i].policy, &param);
    CHECK(result == (cases[i].error ? -1 : 0));
    CHECK(errno == (cases[i].error ? cases[i].error : EDOM));
    // glibc's pthread_getschedparam may answer from a copy that sched_setscheduler bypassed.
    expect_sched(expected);
    return;
  }
  CHECK(pthread_setschedparam(pthread_self(), cases[i].policy, &param) == cases[i].error);
  expect_current(expected);
}

static void check_bounds(void) {
  static const int timeshared[] = {SCHED_OTHER, SCHED_BATCH, SCHED_IDLE, SCHED_DEADLINE};
  static const int realtime[] = {SCHED_FIFO, SCHED_RR};
  static const int unknown[] = {UNUSED_POLICY, UNKNOWN_POLICY, -1, SCHED_FIFO | SCHED_RESET_ON_FORK};
  for (size_t i = 0; i < sizeof timeshared / sizeof *timeshared; i++) {
    CHECK(sched_get_priority_min(timeshared[i]) == 0);
    CHECK(sched_get_priority_max(timeshared[i]) == 0);
  }
  for (size_t i = 0; i < sizeof realtime / sizeof *realtime; i++) {
    CHECK(sched_get_priority_min(realtime[i]) == 1);
    CHECK(sched_get_priority_max(realtime[i]) == 99);
  }
  for (size_t i = 0; i < sizeof unknown / sizeof *unknown; i++) {
    errno = 0;
    CHECK(sched_get_priority_min(unknown[i]) == -1 && errno == EINVAL);
    errno = 0;
    CHECK(sched_get_priority_max(unknown[i]) == -1 && errno == EINVAL);
  }
}

static void check_priority_only(void) {
  struct sched_param param = {.sched_priority = 0};
  CHECK(pthread_setschedprio(pthread_self(), 0) == 0);
  CHECK(sched_setparam(0, &param) == 0);
  for (param.sched_priority = -1; param.sched_priority <= 1; param.sched_priority += 2) {
    CHECK(pthread_setschedprio(pthread_self(), param.sched_priority) == EINVAL);
    errno = 0;
    CHECK(sched_setparam(0, &param) == -1 && errno == EINVAL);
  }
  expect_current(SCHED_OTHER);
}

static void check_arguments(void) {
  struct sched_param param = {.sched_priority = 0};
  errno = 0;
  CHECK(sched_getscheduler(-1) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(sched_getparam(-1, &param) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(sched_setscheduler(-1, SCHED_OTHER, &param) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(sched_getparam(0, NULL) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(sched_setparam(0, NULL) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(sched_setscheduler(0, SCHED_OTHER, NULL) == -1 && errno == EINVAL);
  // A process that does not exist comes before an unknown policy, but not before a negative one.
  errno = 0;
  CHECK(sched_getscheduler(INT_MAX) == -1 && errno == ESRCH);
  errno = 0;
  CHECK(sched_getparam(INT_MAX, &param) == -1 && errno == ESRCH);
  errno = 0;
  CHECK(sched_setscheduler(INT_MAX, UNKNOWN_POLICY, &param) == -1 && errno == ESRCH);
  errno = 0;
  CHECK(sched_setscheduler(INT_MAX, -1, &param) == -1 && errno == EINVAL);
#ifdef __wasi__
  // musl on Linux gets EINVAL from the kernel; glibc reads the pointer itself and crashes.
  int policy;
  CHECK(pthread_setschedparam(pthread_self(), SCHED_OTHER, NULL) == EINVAL);
  CHECK(pthread_getschedparam(pthread_self(), &policy, NULL) == EINVAL);
#endif
}

#ifdef __wasi__
static void check_self_nice(id_t who) {
  CHECK(getpriority(PRIO_PROCESS, who) == 0);
  CHECK(setpriority(PRIO_PROCESS, who, 0) == 0);
  CHECK(setpriority(PRIO_PROCESS, who, -1) == -1 && errno == EACCES);
  CHECK(setpriority(PRIO_PROCESS, who, 1) == -1 && errno == EPERM);
  CHECK(getpriority(PRIO_PROCESS, who) == 0);
}

static void reject_nice(int which, id_t who, int error) {
  errno = 0;
  CHECK(getpriority(which, who) == -1 && errno == error);
  errno = 0;
  CHECK(setpriority(which, who, 0) == -1 && errno == error);
}

static void check_nice(void) {
  check_self_nice(0);
  reject_nice(PRIO_PROCESS, INT_MAX, ESRCH);
  reject_nice(PRIO_PROCESS, (id_t)INT_MAX + 1, ESRCH);
  reject_nice(PRIO_PROCESS, UINT_MAX, ESRCH);
  reject_nice(PRIO_PGRP, 0, ENOTSUP);
  reject_nice(PRIO_USER, 0, ENOTSUP);
  reject_nice(PRIO_USER + 1, 0, EINVAL);
  reject_nice(-1, UINT_MAX, EINVAL);
}
#endif

#ifdef NAMED_PROCESS
// Stand-ins for waffle-process.o: this process is 40, its second task 41, and 7 also lives.
enum { SELF = 40, TASK = 41, OTHER_PROCESS = 7 };
pid_t getpid(void) { return SELF; }
pid_t gettid(void) { return TASK; }
pid_t getsid(pid_t pid) {
  if (pid == OTHER_PROCESS) return 1;
  errno = ESRCH;
  return -1;
}

static void check_processes(void) {
  struct sched_param param = {.sched_priority = UNTOUCHED};
  reject_nice(PRIO_PROCESS, OTHER_PROCESS, EPERM);
  for (pid_t pid = SELF; pid <= TASK; pid++) {
    check_self_nice(pid);
    CHECK(sched_getscheduler(pid) == SCHED_OTHER);
    CHECK(sched_getparam(pid, &param) == 0 && param.sched_priority == 0);
    CHECK(sched_setscheduler(pid, SCHED_OTHER, &param) == 0);
  }
  param.sched_priority = UNTOUCHED;
  errno = 0;
  CHECK(sched_getscheduler(OTHER_PROCESS) == -1 && errno == EPERM);
  errno = 0;
  CHECK(sched_getparam(OTHER_PROCESS, &param) == -1 && errno == EPERM);
  CHECK(param.sched_priority == UNTOUCHED);
  errno = 0;
  CHECK(sched_setscheduler(OTHER_PROCESS, SCHED_OTHER, &param) == -1 && errno == EPERM);
}
#else
static void check_processes(void) {}
#endif

static void init_explicit(pthread_attr_t *attr) {
  CHECK(pthread_attr_init(attr) == 0);
  CHECK(pthread_attr_setinheritsched(attr, PTHREAD_EXPLICIT_SCHED) == 0);
}

static void check_attributes(void) {
  pthread_attr_t attr;
  int value = UNTOUCHED;
  struct sched_param param = {.sched_priority = UNTOUCHED};
  CHECK(pthread_attr_init(&attr) == 0);
  CHECK(pthread_attr_getinheritsched(&attr, &value) == 0 && value == PTHREAD_INHERIT_SCHED);
  CHECK(pthread_attr_getschedpolicy(&attr, &value) == 0 && value == SCHED_OTHER);
  CHECK(pthread_attr_getschedparam(&attr, &param) == 0 && param.sched_priority == 0);
  CHECK(pthread_attr_getscope(&attr, &value) == 0 && value == PTHREAD_SCOPE_SYSTEM);

  CHECK(pthread_attr_setinheritsched(&attr, 2) == EINVAL);
  CHECK(pthread_attr_setinheritsched(&attr, -1) == EINVAL);
  CHECK(pthread_attr_setscope(&attr, PTHREAD_SCOPE_SYSTEM) == 0);
  CHECK(pthread_attr_setscope(&attr, PTHREAD_SCOPE_PROCESS) == ENOTSUP);
  CHECK(pthread_attr_setscope(&attr, 2) == EINVAL);
  CHECK(pthread_attr_destroy(&attr) == 0);

  param.sched_priority = 7;
  init_explicit(&attr);
  CHECK(pthread_attr_setschedpolicy(&attr, SCHED_RR) == 0);
  CHECK(pthread_attr_setschedparam(&attr, &param) == 0);
  param.sched_priority = UNTOUCHED;
  CHECK(pthread_attr_getinheritsched(&attr, &value) == 0 && value == PTHREAD_EXPLICIT_SCHED);
  CHECK(pthread_attr_getschedpolicy(&attr, &value) == 0 && value == SCHED_RR);
  CHECK(pthread_attr_getschedparam(&attr, &param) == 0 && param.sched_priority == 7);
  CHECK(pthread_attr_destroy(&attr) == 0);

  CHECK(pthread_getconcurrency() == 0);
  CHECK(pthread_setconcurrency(0) == 0);
  CHECK(pthread_setconcurrency(-1) == EINVAL);
}

static void check_memalign(void) {
  for (size_t alignment = 16; alignment <= 65536; alignment *= 2) {
    char *p = memalign(alignment, 100);
    CHECK(p && (uintptr_t)p % alignment == 0);
    CHECK(malloc_usable_size(p) >= 100);
    p[0] = p[99] = 1;
    free(p);
  }
  errno = 0;
  CHECK(!memalign(64, PTRDIFF_MAX) && errno == ENOMEM);
  // Volatile, because clang refuses a constant that is not a power of two.
  volatile size_t alignment = 48;
  void *rounded = memalign(alignment, 100);
  CHECK(rounded && (uintptr_t)rounded % 64 == 0);
  free(rounded);
  // No power of two is large enough to round these up to.
  alignment = SIZE_MAX / 2 + 2;
  errno = 0;
  CHECK(!memalign(alignment, 1) && errno == EINVAL);
  alignment = SIZE_MAX;
  errno = 0;
  CHECK(!memalign(alignment, 1) && errno == EINVAL);
}

#if !defined(__wasi__) || defined(_REENTRANT)
static void *run_case(void *index) {
  check_case((size_t)index / 2, (size_t)index % 2);
  return NULL;
}

static void *report_policy(void *policy) {
  struct sched_param param;
  CHECK(pthread_getschedparam(pthread_self(), policy, &param) == 0);
  return NULL;
}

// A new thread starts with its creator's policy.
static void *check_inheritance(void *unused) {
  struct sched_param param = {.sched_priority = 0};
  int inherited, own;
  pthread_t child;
  pthread_setschedparam(pthread_self(), SCHED_BATCH, &param);
  CHECK(pthread_getschedparam(pthread_self(), &own, &param) == 0);
  CHECK(own == (HOST_FIXED_POLICY ? SCHED_OTHER : SCHED_BATCH));
  CHECK(pthread_create(&child, NULL, report_policy, &inherited) == 0);
  CHECK(pthread_join(child, NULL) == 0);
  CHECK(inherited == own);
  return unused;
}

static void *wait_at(void *barrier) {
  pthread_barrier_wait(barrier);
  pthread_barrier_wait(barrier);
  return NULL;
}

// Another thread of the process: alive, then exited but not joined.
static void check_other_thread(void) {
  pthread_barrier_t barrier;
  pthread_t thread;
  int policy = UNTOUCHED;
  struct sched_param param = {.sched_priority = UNTOUCHED};
  const struct sched_param zero = {.sched_priority = 0}, one = {.sched_priority = 1};
  CHECK(pthread_barrier_init(&barrier, NULL, 2) == 0);
  CHECK(pthread_create(&thread, NULL, wait_at, &barrier) == 0);
  pthread_barrier_wait(&barrier);
  CHECK(pthread_getschedparam(thread, &policy, &param) == 0);
  CHECK(policy == SCHED_OTHER && param.sched_priority == 0);
  CHECK(pthread_setschedparam(thread, SCHED_OTHER, &zero) == 0);
  CHECK(pthread_setschedparam(thread, SCHED_FIFO, &one) == EPERM);
  pthread_barrier_wait(&barrier);

  // It exits soon, and nothing but these calls can tell when.
  while (pthread_getschedparam(thread, &policy, &param) == 0)
    sched_yield();
  policy = param.sched_priority = UNTOUCHED;
  CHECK(pthread_getschedparam(thread, &policy, &param) == ESRCH);
  CHECK(policy == UNTOUCHED && param.sched_priority == UNTOUCHED);
  CHECK(pthread_setschedparam(thread, SCHED_OTHER, &zero) == ESRCH);
  CHECK(pthread_setschedparam(thread, UNKNOWN_POLICY, &zero) == ESRCH);
  CHECK(pthread_setschedprio(thread, 0) == ESRCH);
  CHECK(pthread_join(thread, NULL) == 0);
}

static _Atomic int started;

static void *count_start(void *policy) {
  started++;
  return report_policy(policy);
}

// glibc's setters already refuse what its pthread_create would.
static int attributes_refused(pthread_attr_t *attr, size_t i) {
  struct sched_param param = {.sched_priority = cases[i].priority};
  int error = pthread_attr_setschedpolicy(attr, cases[i].policy);
  if (!error) error = pthread_attr_setschedparam(attr, &param);
#ifdef __GLIBC__
  CHECK(!error || error == EINVAL);
#else
  CHECK(!error);
#endif
  return error;
}

static void check_explicit_create(size_t i) {
  pthread_attr_t attr;
  pthread_t thread;
  int policy = UNTOUCHED;
  init_explicit(&attr);
  started = 0;
  if (!attributes_refused(&attr, i)) {
    CHECK(pthread_create(&thread, &attr, count_start, &policy) == cases[i].error);
    if (!cases[i].error) CHECK(pthread_join(thread, NULL) == 0 && policy == cases[i].policy);
    CHECK(started == !cases[i].error);
  }
  CHECK(pthread_attr_destroy(&attr) == 0);
}

// The stacks of REFUSALS failed creates do not fit in the program's memory together.
enum { REFUSALS = 512, REFUSED_STACK = 1 << 20 };

static void check_create(void) {
  pthread_attr_t attr;
  pthread_t thread;
  int policy = UNTOUCHED;
  struct sched_param param = {.sched_priority = 1};
  for (size_t i = 0; i < CASES; i++)
    check_explicit_create(i);

  // Attributes that would be refused are ignored unless the thread asks for them.
  CHECK(pthread_attr_init(&attr) == 0);
  CHECK(pthread_attr_setschedpolicy(&attr, SCHED_FIFO) == 0);
  CHECK(pthread_attr_setschedparam(&attr, &param) == 0);
  CHECK(pthread_create(&thread, &attr, report_policy, &policy) == 0);
  CHECK(pthread_join(thread, NULL) == 0 && policy == SCHED_OTHER);

  started = 0;
  CHECK(pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED) == 0);
  CHECK(pthread_attr_setstacksize(&attr, REFUSED_STACK) == 0);
  for (int i = 0; i < REFUSALS; i++)
    CHECK(pthread_create(&thread, &attr, count_start, &policy) == EPERM);
  CHECK(started == 0);
  CHECK(pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED) == 0);
  CHECK(pthread_create(&thread, &attr, report_policy, &policy) == 0);
  CHECK(pthread_join(thread, NULL) == 0);
  CHECK(pthread_attr_destroy(&attr) == 0);
}

// Linux never lets an unprivileged thread leave SCHED_IDLE, so each case has its own thread.
static void check_cases(void) {
  for (size_t i = 0; i < 2 * CASES; i++) {
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, run_case, (void *)i) == 0);
    CHECK(pthread_join(thread, NULL) == 0);
  }
  pthread_t thread;
  CHECK(pthread_create(&thread, NULL, check_inheritance, NULL) == 0);
  CHECK(pthread_join(thread, NULL) == 0);
  check_other_thread();
  check_create();
}
#else
static void check_cases(void) {
  for (size_t i = 0; i < 2 * CASES; i++)
    check_case(i / 2, i % 2);
}
#endif

int main(void) {
#ifndef __wasi__
  // Take away any limit that would let this user raise a priority.
  const struct rlimit none = {0, 0};
  CHECK(setrlimit(RLIMIT_RTPRIO, &none) == 0 && setrlimit(RLIMIT_NICE, &none) == 0);
#endif
  expect_current(SCHED_OTHER);
  check_bounds();
  check_priority_only();
  check_arguments();
#ifdef __wasi__
  check_nice();
#endif
  check_processes();
  check_attributes();
  check_cases();
  check_memalign();
  puts("scheduling ok");
  return 0;
}
