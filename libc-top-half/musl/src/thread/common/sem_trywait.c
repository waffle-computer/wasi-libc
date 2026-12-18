#include <semaphore.h>
#include <limits.h>
#include "pthread_impl.h"
#if defined(__wasip1__) && !defined(__wasilibc_unmodified_upstream)
#include "waffle_sem_named.h"
#endif

int sem_trywait(sem_t *sem)
{
#if defined(__wasip1__) && !defined(__wasilibc_unmodified_upstream)
	if (__sem_is_named(sem)) return __sem_named_trywait(sem);
#endif
	int val;
	while ((val=sem->__val[0]) & SEM_VALUE_MAX) {
		if (a_cas(sem->__val, val, val-1)==val) return 0;
	}
	errno = EAGAIN;
	return -1;
}
