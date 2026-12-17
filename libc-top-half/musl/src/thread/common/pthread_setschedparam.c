#include "pthread_impl.h"
#include "lock.h"
#ifdef __wasip1__
#include "waffle_sched.h"
#endif

int pthread_setschedparam(pthread_t t, int policy, const struct sched_param *param)
{
#ifdef __wasilibc_unmodified_upstream
	int r;
	sigset_t set;
	__block_app_sigs(&set);
	LOCK(t->killlock);
	r = !t->tid ? ESRCH : -__syscall(SYS_sched_setscheduler, t->tid, policy, param);
	UNLOCK(t->killlock);
	__restore_sigs(&set);
	return r;
#elif defined(__wasip1__)
	if (__waffle_thread_exited(t)) return ESRCH;
	/* Linux's answer. Address 0 does not trap here. */
	if (!param) return EINVAL;
	return __waffle_sched_check(policy, param->sched_priority);
#else
        return ENOTSUP;
#endif
}
