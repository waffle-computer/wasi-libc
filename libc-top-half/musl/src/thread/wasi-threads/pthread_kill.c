#include "pthread_impl.h"
#include "lock.h"
#ifndef __wasilibc_unmodified_upstream
#include <wasi/waffle_reserved_signals.h>
#endif

#ifdef __wasilibc_unmodified_upstream
int pthread_kill(pthread_t t, int sig)
{
	int r;
	sigset_t set;
	/* Block not just app signals, but internal ones too, since
	 * pthread_kill is used to implement pthread_cancel, which
	 * must be async-cancel-safe. */
	__block_all_sigs(&set);
	LOCK(t->killlock);
	r = t->tid ? -__syscall(SYS_tkill, t->tid, sig)
		: (sig+0U >= _NSIG ? EINVAL : 0);
	UNLOCK(t->killlock);
	__restore_sigs(&set);
	return r;
}
#else
/* Waffle: runtime_proc.thread_kill, tgkill within the caller's process, is
 * in waffle-process.o. libc.a reaches it weakly, so a program without the
 * process profile links and gets ENOSYS. The kill-lock section is
 * signal-critical where musl blocks every signal: nothing dispatches while
 * the lock is held, and the dispatching exit runs a handler for a signal the
 * caller sent itself before pthread_kill returns. A program that links no
 * sigaction installs no handler, so it needs no bracket. */
enum { OWNER_MAIN_THREAD = 1 };

weak int __waffle_thread_kill_hook(int local, int sig);
weak hidden void __waffle_signal_defer_enter(void);
weak hidden int __waffle_signal_defer_exit(void);

/* A continuation fork child's leader keeps the local number it had as a
 * secondary in its parent, and the fork reset records it here. */
static pthread_t fork_leader;

hidden void __waffle_pthread_kill_atfork(pthread_t self)
{
	fork_leader = self;
}

/* The owner names the image's main thread 1 and every other thread by its
 * wasi thread-spawn number. */
static int owner_local(pthread_t t, int tid)
{
	if (tid == WASI_INITIAL_THREAD_TID || t == fork_leader)
		return OWNER_MAIN_THREAD;
	return tid;
}

/* A thread that has exited but is not yet joined reads as success, as in
 * musl and glibc. */
static int send_signal(pthread_t t, int sig)
{
	if (!__waffle_thread_kill_hook) return ENOSYS;
	int defer = __waffle_signal_defer_enter && __waffle_signal_defer_exit;
	if (defer) __waffle_signal_defer_enter();
	WEAK_LOCK(t->killlock);
	/* pthread_create stores tid from both threads without killlock. */
	int tid = __atomic_load_n(&t->tid, __ATOMIC_RELAXED);
	int r = tid ? -__waffle_thread_kill_hook(owner_local(t, tid), sig) : 0;
	WEAK_UNLOCK(t->killlock);
	if (defer) __waffle_signal_defer_exit();
	return r;
}

/* Signals 32 to 34 are libc's, as glibc refuses its internal signals. */
int pthread_kill(pthread_t t, int sig)
{
	if (sig && !__waffle_application_signal(sig)) return EINVAL;
	return send_signal(t, sig);
}

/* Whether pthread_cancel can reach another thread. */
hidden int __waffle_pthread_cancel_can_send(void)
{
	return __waffle_thread_kill_hook != 0;
}

/* pthread_cancel's send, which pthread_kill refuses. */
hidden int __waffle_pthread_cancel_send(pthread_t t)
{
	return send_signal(t, SIGCANCEL);
}

/* raise on a secondary thread is pthread_kill(pthread_self(), sig). The
 * image's main thread keeps runtime_proc.signal's raise, which runs a
 * handler before it returns. raise has already checked the signal. */
hidden int __waffle_raise_on_thread(int sig)
{
	pthread_t self = __pthread_self();
	int tid = __atomic_load_n(&self->tid, __ATOMIC_RELAXED);
	if (owner_local(self, tid) == OWNER_MAIN_THREAD)
		return WAFFLE_RAISE_MAIN_THREAD;
	return send_signal(self, sig);
}
#endif
