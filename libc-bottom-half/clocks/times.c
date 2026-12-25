#define _WASI_EMULATED_PROCESS_CLOCKS
#include "children-time.h"
#include <common/time.h>
#include <sys/times.h>
#include <time.h>

_Static_assert(CLOCKS_PER_SEC == NSEC_PER_SEC,
               "This implementation assumes that `clock` is in nanoseconds");

// `clock` is a weak symbol so that application code can override it.
// We want to use the function in libc, so use the libc-internal name.
clock_t __clock(void);

// What sysconf(_SC_CLK_TCK) says, as on Linux.
#define TICKS_PER_SEC 100
#define NSEC_PER_TICK (NSEC_PER_SEC / TICKS_PER_SEC)

clock_t times(struct tms *buffer) {
  // As on Linux, a program may want only the result.
  if (buffer)
    *buffer = (struct tms){.tms_utime = __clock() / NSEC_PER_TICK,
                           .tms_cutime = children_time() / NSEC_PER_TICK};

  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return now.tv_sec * TICKS_PER_SEC + now.tv_nsec / NSEC_PER_TICK;
}
