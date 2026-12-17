#include <sched.h>
#include <errno.h>
#include "syscall.h"

#ifdef __wasilibc_unmodified_upstream
int sched_getparam(pid_t pid, struct sched_param *param)
{
	return __syscall_ret(-ENOSYS);
}
#else
#include "waffle_sched.h"

int sched_getparam(pid_t pid, struct sched_param *param)
{
	int r = param ? __waffle_sched_target(pid) : EINVAL;
	if (!r) param->sched_priority = 0;
	return __waffle_sched_result(r);
}
#endif
