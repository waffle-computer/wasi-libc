#define _GNU_SOURCE
#include <unistd.h>
#include "waffle_sched.h"

/* waffle-process.o defines these. Without it there are no other processes. */
weak pid_t getpid(void);
weak pid_t gettid(void);
weak pid_t getsid(pid_t);

int __waffle_sched_check(int policy, int priority)
{
	switch (policy & ~SCHED_RESET_ON_FORK) {
	case SCHED_OTHER:
	case SCHED_BATCH:
	case SCHED_IDLE:
		if (priority) return EINVAL;
		return policy == SCHED_OTHER ? 0 : EPERM;
	case SCHED_FIFO:
	case SCHED_RR:
		if (priority < WAFFLE_SCHED_REALTIME_MIN || priority > WAFFLE_SCHED_REALTIME_MAX)
			return EINVAL;
		return EPERM;
	}
	/* SCHED_DEADLINE too: Linux takes it only through sched_setattr. */
	return EINVAL;
}

int __waffle_sched_target(pid_t pid)
{
	if (pid < 0) return EINVAL;
	if (!pid || (getpid && pid == getpid()) || (gettid && pid == gettid())) return 0;
	return getsid && getsid(pid) >= 0 ? EPERM : ESRCH;
}
