// clock, times and getrusage, with a host that answers what each part of the test asks for.
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);          \
      _Exit(1);                                                                \
    }                                                                          \
  } while (0)

enum { MONOTONIC = 1, PROCESS = 2, REFUSED = 8, SECOND = 1000000000 };
#ifdef PROFILE
#define CHILDREN (UINT64_C(4294967301) * SECOND + 987654321)
#else
#define CHILDREN 0
#endif

// The program starts at this time of a clock that began long before.
#define BEGAN (UINT64_C(7000) * SECOND + 900000000)
static uint64_t process, monotonic = BEGAN;
static int has_process_clock, children_error;

int32_t __wrap___imported_wasi_snapshot_preview1_clock_time_get(int32_t clock, int64_t precision,
                                                                int32_t out) {
  (void)precision;
  CHECK(clock == MONOTONIC || clock == PROCESS);
  if (clock == PROCESS && !has_process_clock) return REFUSED;
  *(uint64_t *)(uintptr_t)out = clock == PROCESS ? process : monotonic;
  return 0;
}
int32_t __wrap___waffle_rp_children_cpu_time(uint64_t *out) {
  if (children_error == 0) *out = CHILDREN;
  return children_error;
}

// sysconf links it, but only asks for it with other names.
int32_t __wrap___waffle_rp_prlimit(int32_t pid, int32_t resource, const void *next, void *old) {
  (void)pid, (void)resource, (void)next, (void)old;
  _Exit(1);
}

static int is(struct timeval time, uint64_t nanoseconds) {
  return time.tv_sec == (time_t)(nanoseconds / SECOND) &&
         time.tv_usec == (suseconds_t)(nanoseconds % SECOND / 1000);
}

static void tell(uint64_t own, uint64_t children) {
  const uint64_t tick = SECOND / sysconf(_SC_CLK_TCK);
  struct rusage usage;
  struct tms spent;
  errno = 0;
  CHECK(clock() == (clock_t)own);

  memset(&usage, 0x5a, sizeof usage);
  CHECK(getrusage(RUSAGE_SELF, &usage) == 0);
  CHECK(is(usage.ru_utime, own) && is(usage.ru_stime, 0));
  memset(&usage, 0x5a, sizeof usage);
  CHECK(getrusage(RUSAGE_CHILDREN, &usage) == 0);
  CHECK(is(usage.ru_utime, children) && is(usage.ru_stime, 0));

  memset(&spent, 0x5a, sizeof spent);
  CHECK(times(&spent) == (clock_t)(monotonic / tick));
  CHECK(spent.tms_utime == (clock_t)(own / tick) && spent.tms_stime == 0);
  CHECK(spent.tms_cutime == (clock_t)(children / tick) && spent.tms_cstime == 0);
  CHECK(times(NULL) == (clock_t)(monotonic / tick));
  CHECK(errno == 0);
}

int main(void) {
  // A host without a clock for processes: the time since the start.
  monotonic = BEGAN + UINT64_C(2) * SECOND + 300000001;
  tell(UINT64_C(2) * SECOND + 300000001, CHILDREN);

  // With one: what this process has used, however long it has waited.
  has_process_clock = 1;
  process = 0;
  tell(0, CHILDREN);
  process = UINT64_C(4294967299) * SECOND + 123456789;
  monotonic += UINT64_C(90) * SECOND;
  tell(process, CHILDREN);

  // A kernel that doesn't tell the time of children.
  children_error = -ENOSYS;
  tell(process, 0);

  struct rusage usage;
  CHECK(getrusage(77, &usage) == -1 && errno == EINVAL);
  puts("process time ok");
}
