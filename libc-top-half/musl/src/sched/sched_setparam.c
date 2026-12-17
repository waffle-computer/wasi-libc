#include <sched.h>
#include <errno.h>
#include "syscall.h"

#ifdef __wasilibc_unmodified_upstream
int sched_setparam(pid_t pid, const struct sched_param *param)
{
	return __syscall_ret(-ENOSYS);
}
#else
#include "waffle_sched.h"

int sched_setparam(pid_t pid, const struct sched_param *param)
{
	return sched_setscheduler(pid, SCHED_OTHER, param);
}
#endif
