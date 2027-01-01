#include "stdio_impl.h"
#include "lock.h"
#include "fork_impl.h"

static FILE *ofl_head;
#ifdef __wasm_atomics__
DECLARE_STRONG_LOCK(__waffle_stdio_ofl_lock, hidden);
#define ofl_lock __waffle_stdio_ofl_lock
#else
DECLARE_STRONG_LOCK(ofl_lock, static);
#endif

FILE **__ofl_lock()
{
	STRONG_LOCK(ofl_lock);
	return &ofl_head;
}

void __ofl_unlock()
{
	STRONG_UNLOCK(ofl_lock);
}

#ifdef __wasm_atomics__
static FILE *volatile dummy = 0;
weak_alias(dummy, __stdin_used);
weak_alias(dummy, __stdout_used);
weak_alias(dummy, __stderr_used);

static void release_lost_lock(FILE *f, int tid)
{
	if (!f || f->lock <= 0 || (f->lock & ~MAYBE_WAITERS) == tid) return;
	f->lock = 0;
	f->lockcount = 0;
}

/* Waffle: the child of fork has one thread, and nobody else can release what
 * the other threads of the parent held. As in glibc, their streams are free.
 * The caller holds the list. */
hidden void __waffle_stdio_atfork(int tid)
{
	for (FILE *f = ofl_head; f; f = f->next) release_lost_lock(f, tid);
	release_lost_lock(__stdin_used, tid);
	release_lost_lock(__stdout_used, tid);
	release_lost_lock(__stderr_used, tid);
}
#endif
