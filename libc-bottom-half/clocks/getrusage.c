#define _WASI_EMULATED_PROCESS_CLOCKS
#include "children-time.h"
#include <common/time.h>
#include <errno.h>
#include <sys/resource.h>
#include <time.h>

// `clock` is a weak symbol so that application code can override it.
// We want to use the function in libc, so use the libc-internal name.
clock_t __clock(void);

int getrusage(int who, struct rusage *r_usage) {
  uint64_t used;
  switch (who) {
  case RUSAGE_SELF:
    used = __clock();
    break;
  case RUSAGE_CHILDREN:
    used = children_time();
    break;
  default:
    errno = EINVAL;
    return -1;
  }
  // The host tells no time of its own apart, so all of it is user time.
  *r_usage = (struct rusage){.ru_utime = {
      .tv_sec = used / NSEC_PER_SEC,
      .tv_usec = used % NSEC_PER_SEC / NSEC_PER_USEC,
  }};
  return 0;
}
