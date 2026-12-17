#include <sched.h>
#include <errno.h>
#include "syscall.h"

#ifdef __wasilibc_unmodified_upstream
int sched_setscheduler(pid_t pid, int sched, const struct sched_param *param)
{
	return __syscall_ret(-ENOSYS);
}
#else
#include "waffle_sched.h"

int sched_setscheduler(pid_t pid, int policy, const struct sched_param *param)
{
	/* Linux refuses a negative policy before it looks for the process. */
	int r = param && policy >= 0 ? __waffle_sched_target(pid) : EINVAL;
	if (!r) r = __waffle_sched_check(policy, param->sched_priority);
	return __waffle_sched_result(r);
}
#endif
