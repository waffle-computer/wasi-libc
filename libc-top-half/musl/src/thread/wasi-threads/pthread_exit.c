#include "pthread_impl.h"

hidden _Noreturn void __pthread_exit_throw(void);

_Noreturn void __pthread_exit(void *result)
{
	__pthread_exit_begin(result);
	int tid = __atomic_load_n(&__pthread_self()->tid, __ATOMIC_RELAXED);
	if (tid != WASI_INITIAL_THREAD_TID)
		__pthread_exit_throw();

	/* Main has no thread start boundary. Finish exits or parks it. */
	__pthread_exit_finish();
	__builtin_unreachable();
}

weak_alias(__pthread_exit, pthread_exit);
