#define _GNU_SOURCE
#include "pthread_impl.h"
#include "stdio_impl.h"
#include <stddef.h>
#include <stdlib.h>

static void dummy_0(void) {}
weak_alias(dummy_0, __waffle_fork_thread_return);
weak_alias(dummy_0, __pthread_tsd_run_dtors);
weak_alias(dummy_0, __do_orphaned_stdio_locks);

weak hidden void __waffle_signal_defer_enter(void);
weak hidden int __waffle_signal_defer_exit(void);
/* Waffle: each blocks every application signal on the caller. The second is
 * linked with ppoll and pselect, the first with every other call that gives a
 * signal a handler or a thread its own mask, even for one wait. Without them
 * every thread has main's mask and no signal has a handler, so main's choice
 * of signals is any thread's. See wasi/waffle_exit_mask.h. */
weak hidden void __waffle_signal_block_exit(void);
weak hidden void __waffle_poll_block_exit(void);
/* Waffle: runtime_proc.thread_exit in waffle-process.o. Without it nothing
 * is imported and the kernel learns of the exit when the thread returns. */
weak int __waffle_thread_exit_hook(void);

static void block_exit_signals(void)
{
	if (__waffle_signal_block_exit) __waffle_signal_block_exit();
	else if (__waffle_poll_block_exit) __waffle_poll_block_exit();
}

static int tl_lock_count;
static int tl_lock_waiters;

void __tl_lock(void)
{
	/* The creator may still be publishing this same TID. */
	int tid = __atomic_load_n(&__pthread_self()->tid, __ATOMIC_RELAXED);
	int val = __thread_list_lock;
	if (val == tid) {
		tl_lock_count++;
		return;
	}
	while ((val = a_cas(&__thread_list_lock, 0, tid)))
		__wait(&__thread_list_lock, &tl_lock_waiters, val, 0);
}

void __tl_unlock(void)
{
	if (tl_lock_count) {
		tl_lock_count--;
		return;
	}
	a_store(&__thread_list_lock, 0);
	if (tl_lock_waiters) __wake(&__thread_list_lock, 1, 0);
}

void __tl_sync(pthread_t td)
{
	a_barrier();
	int val = __thread_list_lock;
	if (!val) return;
	__wait(&__thread_list_lock, &tl_lock_waiters, val, 0);
	if (tl_lock_waiters) __wake(&__thread_list_lock, 1, 0);
}

static void *map_base_deferred_free;

void __pthread_drain_deferred_free(void)
{
	/* called with __tl_lock held */
	free(map_base_deferred_free);
	map_base_deferred_free = NULL;
}

static void repair_child_thread_state(void)
{
	pthread_t self = __pthread_self();

	/* Discard copied lock, waiter and deferred-free state without waking
	 * vanished peers or freeing vanished stacks. */
	a_store(&__thread_list_lock, 0);
	tl_lock_count = 0;
	tl_lock_waiters = 0;
	map_base_deferred_free = NULL;

	/* Rebuild the singleton list while keeping caller TLS, stack, mapping,
	 * errno, locale, TSD values, cancel settings and cleanup frames. Keep a
	 * nonzero caller tid so inherited locks owned by parent main
	 * (WASI_INITIAL_THREAD_TID) or vanished siblings never falsely match the
	 * child leader, while caller-owned atfork mutexes keep matching. */
	self->prev = self->next = self;
	if (!self->tid) self->tid = WASI_INITIAL_THREAD_TID;
	self->detach_state = DT_JOINABLE;
	self->result = 0;
	self->cancel = 0;
	self->cancelpoint = 0;
	self->timer_id = 0;
	self->killlock = 0;
	self->robust_list.head = &self->robust_list.head;
	self->robust_list.off = 0;
	self->robust_list.pending = 0;
	self->stdio_locks = 0;

	/* Preserve libc.threaded as the completed first-thread setup flag. */
	libc.threads_minus_1 = 0;
	libc.need_locks = 0;
}

hidden void __waffle_tl_atfork(int who)
{
	if (who < 0) __tl_lock();
	else if (who == 0) __tl_unlock();
	else repair_child_thread_state();
}

void __do_cleanup_push(struct __ptcb *cb)
{
	struct pthread *self = __pthread_self();
	cb->__next = self->cancelbuf;
	self->cancelbuf = cb;
}

void __do_cleanup_pop(struct __ptcb *cb)
{
	__pthread_self()->cancelbuf = cb->__next;
}

/* Run before unwinding. Cleanup records and their arguments can live
 * on the caller's stack. Never publish DT_EXITING across callbacks. */
void __pthread_exit_begin(void *result)
{
	__waffle_fork_thread_return();
	pthread_t self = __pthread_self();
	if (self->exit_in_progress) __builtin_trap();
	self->exit_in_progress = 1;
	self->canceldisable = PTHREAD_CANCEL_DISABLE;
	self->cancelasync = PTHREAD_CANCEL_DEFERRED;
	self->result = result;

	while (self->cancelbuf) {
		void (*f)(void *) = self->cancelbuf->__f;
		void *x = self->cancelbuf->__x;
		self->cancelbuf = self->cancelbuf->__next;
		f(x);
		__waffle_fork_thread_return();
	}

	__pthread_tsd_run_dtors();
}

void __pthread_exit_finish(void)
{
	pthread_t self = __pthread_self();
	int defer = __waffle_signal_defer_enter && __waffle_signal_defer_exit;
	if (defer) __waffle_signal_defer_enter();

	/* This atomic potentially competes with a concurrent pthread_detach
	 * call; the loser is responsible for freeing thread resources. */
	int state = a_cas(&self->detach_state, DT_JOINABLE, DT_EXITING);

	WEAK_LOCK(self->killlock);
	__tl_lock();

	if (self->next == self) {
		self->detach_state = state;
		__tl_unlock();
		WEAK_UNLOCK(self->killlock);
		if (defer) __waffle_signal_defer_exit();
		exit(0);
	}

	int main_thread = self->tid == WASI_INITIAL_THREAD_TID;
	/* Tell the kernel this thread is finishing before a joiner can see it
	 * gone, so a create made right after pthread_join finds its place free.
	 * The result is ignored: the kernel frees the place when the thread
	 * returns anyway, and an announcement never changes how it exits. */
	if (!main_thread && __waffle_thread_exit_hook) __waffle_thread_exit_hook();
	/* Main parks instead of returning, so the kernel still counts it as a
	 * thread that can take signals. Block them: the kernel then gives a
	 * process signal, even one already pending here, to a live thread that
	 * does not block it. musl blocks before it takes the locks above and
	 * restores the mask when the last thread calls exit. Here the deferral
	 * covers the locks, so the mask changes only once the exit is certain. */
	if (main_thread) block_exit_signals();
	self->tid = 0;
	WEAK_UNLOCK(self->killlock);

	enum { MUTEX_SHARED = 128, OWNER_DIED = 0x40000000 };
	volatile void *volatile *rp;
	while ((rp=self->robust_list.head) && rp != &self->robust_list.head) {
		pthread_mutex_t *m = (void *)((char *)rp
			- offsetof(pthread_mutex_t, _m_next));
		int waiters = m->_m_waiters;
		int priv = (m->_m_type & MUTEX_SHARED) ^ MUTEX_SHARED;
		self->robust_list.pending = rp;
		self->robust_list.head = *rp;
		int cont = a_swap(&m->_m_lock, OWNER_DIED);
		self->robust_list.pending = 0;
		if (cont < 0 || waiters)
			__wake(&m->_m_lock, 1, priv);
	}

	__do_orphaned_stdio_locks();

	/* Unlink only after all calls that depend on need_locks. */
	if (!--libc.threads_minus_1) libc.need_locks = -1;
	self->next->prev = self->prev;
	self->prev->next = self->next;
	self->prev = self->next = self;

	if (state != DT_DETACHED) {
		a_store(&self->detach_state, DT_EXITED);
		__wake(&self->detach_state, 1, 1);
	} else if (self->map_base) {
		/* The active stack is still in use. Defer at most one mapping
		 * until the next allocation or detached exit under the lock. */
		__pthread_drain_deferred_free();
		map_base_deferred_free = self->map_base;
	}

	/* Secondary threads return with the list locked. Only the assembly
	 * trampoline can release it without accessing the stack afterwards. */
	if (!main_thread) return;

	/* Main has static storage. Release the list and stay parked with
	 * signals blocked and deferred until the last live thread terminates the process. */
	static volatile int parked;
	__tl_unlock();
	for (;;) __futexwait(&parked, 0, 1);
}
