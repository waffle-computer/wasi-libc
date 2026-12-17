#include "waffle_sched.h"

/* Its own member: every program that creates a thread links it. */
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
