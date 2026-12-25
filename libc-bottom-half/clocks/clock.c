#define _WASI_EMULATED_PROCESS_CLOCKS
#include <common/time.h>
#include <errno.h>
#include <time.h>

_Static_assert(CLOCKS_PER_SEC == NSEC_PER_SEC,
               "This implementation assumes that `clock` is in nanoseconds");

// The monotonic clock at the start of the program, for a host that has no clock
// for the CPU time of a process.
static struct timespec start;

// Use a priority of 10 to run fairly early in the implementation-reserved
// constructor priority range.
__attribute__((constructor(10))) static void init(void) {
  clock_gettime(CLOCK_MONOTONIC, &start);
}

// Define the libc symbol as `__clock` so that we can reliably call it
// from elsewhere in libc.
clock_t __clock(void) {
  struct timespec now;
  int before = errno;
  if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now) == 0)
    return now.tv_sec * NSEC_PER_SEC + now.tv_nsec;
  errno = before;
  // Not every WASI host has a concept of a process. Then this is the time since
  // the program started, with the time in which it waited and in which other
  // processes ran, so this function is only declared by the headers if
  // `_WASI_EMULATED_PROCESS_CLOCKS` is defined.
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (now.tv_sec - start.tv_sec) * NSEC_PER_SEC - start.tv_nsec + now.tv_nsec;
}

// Define a user-visible alias as a weak symbol.
__attribute__((__weak__, __alias__("__clock"))) clock_t clock(void);
