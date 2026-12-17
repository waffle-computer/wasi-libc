#include "pthread_impl.h"
#include "lock.h"
#ifdef __wasip1__
#include "waffle_sched.h"
#endif

int pthread_setschedprio(pthread_t t, int prio)
{
#ifdef __wasilibc_unmodified_upstream
	int r;
	sigset_t set;
	__block_app_sigs(&set);
	LOCK(t->killlock);
	r = !t->tid ? ESRCH : -__syscall(SYS_sched_setparam, t->tid, &prio);
	UNLOCK(t->killlock);
	__restore_sigs(&set);
	return r;
#elif defined(__wasip1__)
	if (__waffle_thread_exited(t)) return ESRCH;
	return __waffle_sched_check(SCHED_OTHER, prio);
#else
        return ENOTSUP;
#endif
}
