#ifndef WAFFLE_SCHED_H
#define WAFFLE_SCHED_H

#include <errno.h>
#include <features.h>
#include <sched.h>
#include "pthread_impl.h"

/* Waffle: the host schedules threads and gives a program no control over it,
 * so every thread is SCHED_OTHER at priority 0 for its whole life. These calls
 * report that, and refuse any change the way Linux refuses an unprivileged
 * thread. */

#define WAFFLE_SCHED_REALTIME_MIN 1
#define WAFFLE_SCHED_REALTIME_MAX 99

/* 0 when a thread already has this policy and priority, EINVAL when Linux
 * accepts them for no thread, EPERM otherwise. */
hidden int __waffle_sched_check(int policy, int priority);

/* 0 when pid names the caller, as 0, getpid() or gettid(). EPERM for another
 * process, ESRCH when there is none, EINVAL for a negative pid. */
hidden int __waffle_sched_target(pid_t pid);

/* An exited thread has cleared its tid. pthread_create stores tid from both
 * threads without killlock. Nothing is sent to the thread, so the lock that
 * musl holds across its system call has nothing to protect here. */
static inline int __waffle_thread_exited(pthread_t t)
{
	return !__atomic_load_n(&t->tid, __ATOMIC_RELAXED);
}

/* The sched_* calls' 0, or -1 with errno. */
static inline int __waffle_sched_result(int error)
{
	if (!error) return 0;
	errno = error;
	return -1;
}

#endif
