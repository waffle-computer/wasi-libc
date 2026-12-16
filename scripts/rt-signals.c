// Real-time signal numbers and the syscall stub, on a stock WASI engine.
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <unistd.h>

#if defined(SYS_gettid) || defined(SYS_pidfd_open) || defined(SYS_rt_sigqueueinfo)
#error "sys/syscall.h must define no SYS_* numbers"
#endif

// musl's thread sources reserve 32 to 34; glibc reserves 32 and 33.
#define FIRST_FREE_RT_SIGNAL 35
#define LINUX_GETPID 39
#define LINUX_PIDFD_OPEN 434

static int fails_enosys(long number) {
  errno = 0;
  return syscall(number, 0, 0) == -1 && errno == ENOSYS;
}

static int failed(const char *what) {
  printf("FAIL %s\n", what);
  return 1;
}

int main(void) {
  if (SIGRTMIN != FIRST_FREE_RT_SIGNAL) return failed("SIGRTMIN");
  if (SIGRTMAX != _NSIG - 1) return failed("SIGRTMAX");
  sigset_t set;
  if (sigemptyset(&set) || sigaddset(&set, SIGRTMIN) || sigaddset(&set, SIGRTMAX))
    return failed("sigaddset of the real-time range");
  if (!fails_enosys(0) || !fails_enosys(LINUX_GETPID) || !fails_enosys(LINUX_PIDFD_OPEN) ||
      !fails_enosys(-1))
    return failed("syscall ENOSYS");
  puts("rt signals ok");
  return 0;
}
