#include <pthread.h>
#include <time.h>
#include <errno.h>
#include "futex.h"
#include "syscall.h"
#include "pthread_impl.h"
#include <wasi/libc.h>

#ifdef __wasilibc_unmodified_upstream
#define IS32BIT(x) !((x)+0x80000000ULL>>32)
#define CLAMP(x) (int)(IS32BIT(x) ? (x) : 0x7fffffffU+((0ULL+(x))>>63))

static int __futex4_cp(volatile void *addr, int op, int val, const struct timespec *to)
{
	int r;
#ifdef SYS_futex_time64
	time_t s = to ? to->tv_sec : 0;
	long ns = to ? to->tv_nsec : 0;
	r = -ENOSYS;
	if (SYS_futex == SYS_futex_time64 || !IS32BIT(s))
		r = __syscall_cp(SYS_futex_time64, addr, op, val,
			to ? ((long long[]){s, ns}) : 0);
	if (SYS_futex == SYS_futex_time64 || r!=-ENOSYS) return r;
	to = to ? (void *)(long[]){CLAMP(s), ns} : 0;
#endif
	r = __syscall_cp(SYS_futex, addr, op, val, to);
	if (r != -ENOSYS) return r;
	return __syscall_cp(SYS_futex, addr, op & ~FUTEX_PRIVATE, val, to);
}

static volatile int dummy = 0;
weak_alias(dummy, __eintr_valid_flag);
#elif defined(__wasi_pthread_exit__)
#include <wasi/waffle_cancel.h>

/* Waffle: pthread_cancel.o defines it, so a program that never cancels
 * passes no cancellation flag and links no cancellation code. */
weak hidden long __cancel(void);

/* The request flag the wait tests, unless cancellation is disabled. */
static volatile int *cancel_flag(void)
{
	pthread_t self = __pthread_self();
	if (!__cancel || self->canceldisable == PTHREAD_CANCEL_DISABLE) return 0;
	return &self->cancel;
}

/* musl's order: the futex wait tests the flag last before it sleeps, and the
 * flag is tested again after any return. A canceled waiter passes on a wake
 * it may have consumed. Enabled cancellation exits here; masked cancellation
 * (pthread_cond_wait's) returns ECANCELED. The marker is set during the wait,
 * so that SIGCANCEL ends it. Without it the host may make the wait again. */
static int wait_cp(volatile int *addr, int val, clockid_t clk,
	const struct timespec *at, int priv)
{
	volatile int *cancel = cancel_flag();
	int outer = cancel ? __waffle_cancel_swap_marker(1) : 0;
	int r = -__wasilibc_futex_wait_cp(addr, val, clk, at,
		__WASILIBC_FUTEX_TIMESPEC_ABSOLUTE, cancel);
	if (!cancel) return r;
	__waffle_cancel_swap_marker(outer);
	if (r != ECANCELED && !__atomic_load_n(cancel, __ATOMIC_ACQUIRE)) return r;
	if (!r || r == EINTR) __wake(addr, 1, priv);
	return -__cancel();
}
#endif

int __timedwait_cp(volatile int *addr, int val,
	clockid_t clk, const struct timespec *at, int priv)
{
	int r;
	if (at) {
		if (at->tv_nsec >= 1000000000UL) return EINVAL;
		if (at->tv_nsec < 0) return EINVAL;
	}
#ifdef __wasilibc_unmodified_upstream
	struct timespec to, *top=0;

	if (priv) priv = FUTEX_PRIVATE;

	if (at) {
		if (at->tv_nsec >= 1000000000UL) return EINVAL;
		if (__clock_gettime(clk, &to)) return EINVAL;
		to.tv_sec = at->tv_sec - to.tv_sec;
		if ((to.tv_nsec = at->tv_nsec - to.tv_nsec) < 0) {
			to.tv_sec--;
			to.tv_nsec += 1000000000;
		}
		if (to.tv_sec < 0) return ETIMEDOUT;
		top = &to;
	}

	r = -__futex4_cp(addr, FUTEX_WAIT|priv, val, top);
#elif defined(__wasi_pthread_exit__)
	r = wait_cp(addr, val, clk, at, priv);
#else
        r = -__wasilibc_futex_wait(addr, val, clk, at, __WASILIBC_FUTEX_TIMESPEC_ABSOLUTE);
#endif
	if (r != EINTR && r != ETIMEDOUT && r != ECANCELED) r = 0;
#ifdef __wasilibc_unmodified_upstream
	/* Mitigate bug in old kernels wrongly reporting EINTR for non-
	 * interrupting (SA_RESTART) signal handlers. This is only practical
	 * when NO interrupting signal handlers have been installed, and
	 * works by sigaction tracking whether that's the case. */
	if (r == EINTR && !__eintr_valid_flag) r = 0;
#endif

	return r;
}

int __timedwait(volatile int *addr, int val,
	clockid_t clk, const struct timespec *at, int priv)
{
	int cs, r;
	__pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cs);
	r = __timedwait_cp(addr, val, clk, at, priv);
	__pthread_setcancelstate(cs, 0);
	return r;
}
