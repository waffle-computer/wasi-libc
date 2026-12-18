#include <semaphore.h>
#include <limits.h>
#include "pthread_impl.h"
#if defined(__wasip1__) && !defined(__wasilibc_unmodified_upstream)
#include "waffle_sem_named.h"
#endif

static void cleanup(void *p)
{
	a_dec(p);
}

int sem_timedwait(sem_t *restrict sem, const struct timespec *restrict at)
{
#if defined(__wasip1__) && !defined(__wasilibc_unmodified_upstream)
	if (__sem_is_named(sem)) return __sem_named_timedwait(sem, at);
#endif
	pthread_testcancel();

	if (!sem_trywait(sem)) return 0;

	int spins = 100;
	while (spins-- && !(sem->__val[0] & SEM_VALUE_MAX) && !sem->__val[1])
		a_spin();

	while (sem_trywait(sem)) {
		int r, priv = sem->__val[2];
		a_inc(sem->__val+1);
		a_cas(sem->__val, 0, 0x80000000);
		pthread_cleanup_push(cleanup, (void *)(sem->__val+1));
		r = __timedwait_cp(sem->__val, 0x80000000, CLOCK_REALTIME, at, priv);
		pthread_cleanup_pop(1);
		if (r) {
#ifdef __wasi_pthread_exit__
			/* The interrupted wait may have consumed a post's wake. */
			if (r == EINTR) __wake(sem->__val, 1, priv);
#endif
			errno = r;
			return -1;
		}
	}
	return 0;
}
