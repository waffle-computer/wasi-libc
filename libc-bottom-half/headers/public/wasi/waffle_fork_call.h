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
 * handler of the same call, EAGAIN when no process is left or another thread has the list of open
 * files or the lock of syslog at every try, and ENOMEM without memory for the copy.
 *
 * The call tries for those two locks at once and after each of 1000 pauses of a millisecond, so it
 * fails after about a second if a thread keeps one. Only the pauses are limited. How long the call
 * waits for the copies of other callers and for the other locks of libc is neither limited nor
 * counted.
 *
 * The copy begins when every other thread has stopped at a call to the kernel. Waffle's page can
 * run a program of its own unchanged, without checkpoints in its loops and atomic waits. There a
 * thread that sleeps on a lock this call holds never stops, and the call never returns. Prepare
 * such a program with wafflify if its threads can wait for each other. Waffle does it by itself for
 * every other program.
 *
 * The handlers of pthread_atfork run as they do for fork().
 */
pid_t __waffle_fork_call(int (*child)(void *), void *argument);

#ifdef __cplusplus
}
#endif

#endif
