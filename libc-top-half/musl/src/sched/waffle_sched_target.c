#define _GNU_SOURCE
#include <unistd.h>
#include "waffle_sched.h"

/* waffle-process.o defines these. Without it there are no other processes. */
weak pid_t getpid(void);
weak pid_t gettid(void);
weak pid_t getsid(pid_t);

int __waffle_sched_target(pid_t pid)
{
	if (pid < 0) return EINVAL;
	if (!pid || (getpid && pid == getpid()) || (gettid && pid == gettid())) return 0;
	return getsid && getsid(pid) >= 0 ? EPERM : ESRCH;
}
