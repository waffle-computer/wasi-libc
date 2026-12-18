#include <semaphore.h>
#include <limits.h>
#if defined(__wasip1__) && !defined(__wasilibc_unmodified_upstream)
#include "waffle_sem_named.h"
#endif

int sem_getvalue(sem_t *restrict sem, int *restrict valp)
{
#if defined(__wasip1__) && !defined(__wasilibc_unmodified_upstream)
	if (__sem_is_named(sem)) return __sem_named_getvalue(sem, valp);
#endif
	int val = sem->__val[0];
	*valp = val & SEM_VALUE_MAX;
	return 0;
}
