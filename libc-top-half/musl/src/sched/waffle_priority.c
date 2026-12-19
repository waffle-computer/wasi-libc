#include <limits.h>
#include <sys/resource.h>
#include "waffle_sched.h"

static int priority_target(int which, id_t who)
{
	if (which == PRIO_PGRP || which == PRIO_USER) return ENOTSUP;
	if (which != PRIO_PROCESS) return EINVAL;
	if (who > INT_MAX) return ESRCH;
	return __waffle_sched_target((pid_t)who);
}

/* The browser fixes nice at zero, the value reported by /proc. */
int getpriority(int which, id_t who)
{
	return __waffle_sched_result(priority_target(which, who));
}

int setpriority(int which, id_t who, int nice)
{
	int error = priority_target(which, who);
	if (error) return __waffle_sched_result(error);
	if (nice < 0) return __waffle_sched_result(EACCES);
	if (nice > 0) return __waffle_sched_result(EPERM);
	return 0;
}
