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
