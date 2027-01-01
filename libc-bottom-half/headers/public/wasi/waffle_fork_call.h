#ifndef __wasi_waffle_fork_call_h
#define __wasi_waffle_fork_call_h

#define __NEED_pid_t
#include <bits/alltypes.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Starts a child process that calls child(argument) in a copy of the caller's memory, with the
 * calling thread as its only one, and ends with the result as its exit status. The program needs
 * no transformation, because the call returns only in the parent.
 *
 * Returns the child's pid, or -1 with errno: ENOSYS in a signal handler, EDEADLK in a prepare
 * handler of the same call, EAGAIN when no process is left or when at every try another thread has
 * the list of open files or the lock of syslog, or is in a call that changes or syncs a shared
 * mapping or in mremap for a private one, and ENOMEM without memory for the copy.
 *
 * The call tries at once and after each of 1000 pauses of a millisecond, so it fails after about a
 * second if another thread stays in its way. Only the pauses are limited. How long the call waits
 * for the copies of other callers and for the other locks of libc is neither limited nor counted.
 *
 * The copy begins when every other thread has stopped at a call to the kernel. When Waffle loads a
 * program that wafflify hasn't prepared, it adds such calls to the loops and atomic waits, but not
 * in the page's own programs. There a thread that sleeps in an atomic wait doesn't stop until it has
 * woken and calls the kernel. If it waits for the caller, or for a lock of libc that this call
 * holds, as a thread in malloc can, the call never returns. So prepare such a program with wafflify
 * if it uses this call beside other threads.
 *
 * The handlers of pthread_atfork run as they do for fork().
 */
pid_t __waffle_fork_call(int (*child)(void *), void *argument);

#ifdef __cplusplus
}
#endif

#endif
