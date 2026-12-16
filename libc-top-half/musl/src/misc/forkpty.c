#ifndef __wasilibc_unmodified_upstream
/* Waffle: <pty.h> and <unistd.h> declare forkpty and fork only in the
 * continuation fork profile. */
#define _WAFFLE_CONTINUATION_FORK
#endif
#include <pty.h>
#ifdef __wasilibc_unmodified_upstream /* <pty.h> declares login_tty */
#include <utmp.h>
#endif
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <pthread.h>

#ifndef __wasilibc_unmodified_upstream
/* Waffle: fork is in waffle-continuation-fork.o and waitpid in
 * waffle-process.o, so libc.a reaches both weakly and links without them. */
__attribute__((__weak__)) pid_t fork(void);
__attribute__((__weak__)) pid_t waitpid(pid_t, int *, int);
#endif

int forkpty(int *pm, char *name, const struct termios *tio, const struct winsize *ws)
{
	int m, s, ec=0, p[2], cs;
	pid_t pid=-1;
	sigset_t set, oldset;

#ifndef __wasilibc_unmodified_upstream
	if (!fork || !waitpid) {
		errno = ENOSYS;
		return -1;
	}
#endif
	if (openpty(&m, &s, name, tio, ws) < 0) return -1;

	sigfillset(&set);
	pthread_sigmask(SIG_BLOCK, &set, &oldset);
	pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cs);

	if (pipe2(p, O_CLOEXEC)) {
		close(s);
		goto out;
	}

	pid = fork();
	if (!pid) {
		close(m);
		close(p[0]);
		if (login_tty(s)) {
			write(p[1], &errno, sizeof errno);
			_exit(127);
		}
		close(p[1]);
		pthread_setcancelstate(cs, 0);
		pthread_sigmask(SIG_SETMASK, &oldset, 0);
		return 0;
	}
	close(s);
	close(p[1]);
	if (read(p[0], &ec, sizeof ec) > 0) {
		int status;
		waitpid(pid, &status, 0);
		pid = -1;
		errno = ec;
	}
	close(p[0]);

out:
	if (pid > 0) *pm = m;
	else close(m);

	pthread_setcancelstate(cs, 0);
	pthread_sigmask(SIG_SETMASK, &oldset, 0);

	return pid;
}
