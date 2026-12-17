#include <sched.h>
#include <errno.h>
#include "syscall.h"

#ifdef __wasilibc_unmodified_upstream
int sched_getscheduler(pid_t pid)
{
	return __syscall_ret(-ENOSYS);
}
#else
#include "waffle_sched.h"

int sched_getscheduler(pid_t pid)
{
	_Static_assert(SCHED_OTHER == 0, "success is the policy");
	return __waffle_sched_result(__waffle_sched_target(pid));
}
#endif
