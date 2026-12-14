#include <pthread.h>
#include <errno.h>
#include "libc.h"
#include "lock.h"

#define malloc __libc_malloc
#define calloc undef
#define realloc undef
#define free undef

/* funcs is the newest registration; next leads to older ones and prev back
 * to newer ones. Only pthread_atfork writes the list, and only by adding a
 * new head, so every entry's next pointer and every non-head entry's prev
 * pointer stay fixed once written.
 *
 * fork() runs the three passes with a cursor local to the call, so a
 * handler that leaves fork() through a nonlocal jump cannot change which
 * handlers a later fork() runs, or their order:
 * - __fork_prepare snapshots the list before calling user code. A prepare
 *   handler can create the first peer or escape without stranding a lock.
 *   The threaded fork acquires the registry lock for the arena only
 *   after prepare returns and signals are deferred;
 * - __fork_complete runs the parent or child handlers oldest first, up to
 *   and including that entry. A registration made after the prepare pass
 *   is newer than it and is not visited, so a parent or child handler never
 *   runs without its prepare handler. */
struct __atfork_funcs {
	void (*prepare)(void);
	void (*parent)(void);
	void (*child)(void);
	struct __atfork_funcs *prev, *next;
};

#ifdef __wasm_atomics__
/* Publish after linking both directions. Prepare must not hold a lock at
 * an interrupt checkpoint before signal deferral. */
static _Atomic(struct __atfork_funcs *) funcs;

/* Unlike __lock, the mutex works even before libc.need_locks is set. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

void __fork_lock(void)
{
	if (__pthread_mutex_lock(&lock)) __builtin_trap();
}

void __fork_reset(void)
{
	lock = (pthread_mutex_t)PTHREAD_MUTEX_INITIALIZER;
}
#else
static struct __atfork_funcs *funcs;
DECLARE_STRONG_LOCK(lock, static);
#define __fork_lock() STRONG_LOCK(lock)
#endif

const struct __atfork_funcs *__fork_prepare(void)
{
	struct __atfork_funcs *p, *newest;
#ifndef __wasm_atomics__
	__fork_lock();
#endif
	newest = funcs;
	for (p=newest; p; p=p->next)
		if (p->prepare) p->prepare();
	return newest;
}

void __fork_unlock(void)
{
#ifdef __wasm_atomics__
	if (__pthread_mutex_unlock(&lock)) __builtin_trap();
#else
	STRONG_UNLOCK(lock);
#endif
}

void __fork_complete(const struct __atfork_funcs *newest, int child)
{
	const struct __atfork_funcs *p = newest;
	if (!p) return;
	while (p->next) p = p->next;
	for (;;) {
		void (*f)(void) = child ? p->child : p->parent;
		if (f) f();
		if (p == newest) return;
		p = p->prev;
	}
}

int pthread_atfork(void (*prepare)(void), void (*parent)(void), void (*child)(void))
{
	struct __atfork_funcs *new = malloc(sizeof *new);
	if (!new) return ENOMEM;

	__fork_lock();
	new->next = funcs;
	new->prev = 0;
	new->prepare = prepare;
	new->parent = parent;
	new->child = child;
	if (new->next) new->next->prev = new;
	funcs = new;
	__fork_unlock();
	return 0;
}
