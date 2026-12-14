#include <pthread.h>

static pthread_rwlock_t lock = PTHREAD_RWLOCK_INITIALIZER;

static void checked(int result)
{
#ifdef __wasm_atomics__
	if (result) __builtin_trap();
#else
	(void)result;
#endif
}

void __inhibit_ptc()
{
	checked(pthread_rwlock_wrlock(&lock));
}

void __acquire_ptc()
{
	checked(pthread_rwlock_rdlock(&lock));
}

void __release_ptc()
{
	checked(pthread_rwlock_unlock(&lock));
}

#ifdef __wasm_atomics__
/* The copy contains the writer and may contain waiters from the parent. */
hidden void __reset_ptc(void)
{
	lock = (pthread_rwlock_t)PTHREAD_RWLOCK_INITIALIZER;
}
#endif
