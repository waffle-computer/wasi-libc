#include "pthread_impl.h"
#include "lock.h"
#ifdef __wasip1__
#include "waffle_sched.h"
#endif

int pthread_getschedparam(pthread_t t, int *restrict policy, struct sched_param *restrict param)
{
#ifdef __wasilibc_unmodified_upstream
	int r;
	sigset_t set;
	__block_app_sigs(&set);
	LOCK(t->killlock);
	if (!t->tid) {
		r = ESRCH;
	} else {
		r = -__syscall(SYS_sched_getparam, t->tid, param);
		if (!r) {
			*policy = __syscall(SYS_sched_getscheduler, t->tid);
		}
	}
	UNLOCK(t->killlock);
	__restore_sigs(&set);
	return r;
#elif defined(__wasip1__)
	if (__waffle_thread_exited(t)) return ESRCH;
	/* Linux's answer. Address 0 does not trap here. */
	if (!param) return EINVAL;
	*policy = SCHED_OTHER;
	param->sched_priority = 0;
	return 0;
#else
        return ENOTSUP;
#endif
}
