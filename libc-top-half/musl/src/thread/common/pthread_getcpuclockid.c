#include "pthread_impl.h"
#ifdef __wasip1__
#include "waffle_sched.h"
#endif

int pthread_getcpuclockid(pthread_t t, clockid_t *clockid)
{
#ifdef __wasilibc_unmodified_upstream
	*clockid = (-t->tid-1)*8U + 6;
	return 0;
#elif defined(__wasip1__)
	if (__waffle_thread_exited(t)) return ESRCH;
	/* The host tells a thread only its own time. */
	if (t != __pthread_self()) return ENOENT;
	*clockid = CLOCK_THREAD_CPUTIME_ID;
	return 0;
#else
        return ENOTSUP;
#endif
}
