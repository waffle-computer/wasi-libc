#define _GNU_SOURCE
#ifndef __wasilibc_unmodified_upstream
/* Waffle: <unistd.h> declares daemon and fork only in the continuation fork
 * profile. */
#define _WAFFLE_CONTINUATION_FORK
#endif
#include <fcntl.h>
#include <unistd.h>
#ifndef __wasilibc_unmodified_upstream
#include <errno.h>

/* Waffle: fork is in waffle-continuation-fork.o and setsid in
 * waffle-process.o, so libc.a reaches both weakly, as login_tty reaches
 * setsid, and links without them.
 *
 * daemon() forks once, as glibc and the BSDs do, where musl forks again after
 * setsid(): a threaded continuation-fork child cannot fork again, and both
 * targets share one daemon(). Like glibc, it changes nothing in the caller
 * before the fork succeeds, so a failed fork leaves the caller's working
 * directory and stdio alone. The process stays a session leader without a
 * controlling terminal. */
__attribute__((__weak__)) pid_t fork(void);
__attribute__((__weak__)) pid_t setsid(void);
#endif

#ifdef __wasilibc_unmodified_upstream
int daemon(int nochdir, int noclose)
{
	if (!nochdir && chdir("/"))
		return -1;
	if (!noclose) {
		int fd, failed = 0;
		if ((fd = open("/dev/null", O_RDWR)) < 0) return -1;
		if (dup2(fd, 0) < 0 || dup2(fd, 1) < 0 || dup2(fd, 2) < 0)
			failed++;
		if (fd > 2) close(fd);
		if (failed) return -1;
	}

	switch(fork()) {
	case 0: break;
	case -1: return -1;
	default: _exit(0);
	}

	if (setsid() < 0) return -1;

	switch(fork()) {
	case 0: break;
	case -1: return -1;
	default: _exit(0);
	}

	return 0;
}
#else
int daemon(int nochdir, int noclose)
{
	if (!fork || !setsid) {
		errno = ENOSYS;
		return -1;
	}

	switch(fork()) {
	case 0: break;
	case -1: return -1;
	default: _exit(0);
	}

	if (setsid() < 0) return -1;

	if (!nochdir && chdir("/"))
		return -1;
	if (!noclose) {
		int fd, failed = 0;
		if ((fd = open("/dev/null", O_RDWR)) < 0) return -1;
		if (dup2(fd, 0) < 0 || dup2(fd, 1) < 0 || dup2(fd, 2) < 0)
			failed++;
		if (fd > 2) close(fd);
		if (failed) return -1;
	}

	return 0;
}
#endif
