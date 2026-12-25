#ifndef CLOCKS_CHILDREN_TIME_H
#define CLOCKS_CHILDREN_TIME_H

#include <stdint.h>

// Waffle's waffle-process.o supplies this over runtime_proc.children_cpu_time.
// A program without it has no children.
__attribute__((__weak__)) extern int
__waffle_children_cpu_time_hook(uint64_t *nanoseconds);

// The CPU time of the children that this process has waited for, and of those
// that they have waited for. 0 when the host doesn't tell it.
static inline uint64_t children_time(void) {
  uint64_t nanoseconds = 0;
  if (__waffle_children_cpu_time_hook &&
      __waffle_children_cpu_time_hook(&nanoseconds) != 0)
    return 0;
  return nanoseconds;
}

#endif
