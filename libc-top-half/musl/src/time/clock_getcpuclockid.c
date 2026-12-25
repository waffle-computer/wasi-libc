#define _GNU_SOURCE
#include <time.h>
#include <errno.h>
#include <unistd.h>
#include "syscall.h"

#ifdef __wasilibc_unmodified_upstream
int clock_getcpuclockid(pid_t pid, clockid_t *clk)
{
	struct timespec ts;
	clockid_t id = (-pid-1)*8U + 2;
	int ret = __syscall(SYS_clock_getres, id, &ts);
	if (ret == -EINVAL) ret = -ESRCH;
	if (ret) return -ret;
	*clk = id;
	return 0;
}
#else
/* waffle-process.o defines these. Without it there are no other processes. */
weak pid_t getpid(void);
weak pid_t getsid(pid_t);

int clock_getcpuclockid(pid_t pid, clockid_t *clk)
{
	if (!pid || (getpid && pid == getpid())) {
		*clk = CLOCK_PROCESS_CPUTIME_ID;
		return 0;
	}
	/* The host tells a process only its own time. */
	return pid > 0 && getsid && getsid(pid) >= 0 ? EPERM : ESRCH;
}
#endif
