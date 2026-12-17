#include <sched.h>
#include "syscall.h"

#ifdef __wasilibc_unmodified_upstream
int sched_get_priority_max(int policy)
{
	return syscall(SYS_sched_get_priority_max, policy);
}

int sched_get_priority_min(int policy)
{
	return syscall(SYS_sched_get_priority_min, policy);
}
#else
#include "waffle_sched.h"

static int priority_bound(int policy, int realtime)
{
	switch (policy) {
	case SCHED_FIFO:
	case SCHED_RR:
		return realtime;
	case SCHED_OTHER:
	case SCHED_BATCH:
	case SCHED_IDLE:
	case SCHED_DEADLINE:
		return 0;
	}
	return __waffle_sched_result(EINVAL);
}

int sched_get_priority_max(int policy)
{
	return priority_bound(policy, WAFFLE_SCHED_REALTIME_MAX);
}

int sched_get_priority_min(int policy)
{
	return priority_bound(policy, WAFFLE_SCHED_REALTIME_MIN);
}
#endif
