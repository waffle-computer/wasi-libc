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
 * setsid, and links without them. */
__attribute__((__weak__)) pid_t fork(void);
__attribute__((__weak__)) pid_t setsid(void);
#endif

int daemon(int nochdir, int noclose)
{
#ifndef __wasilibc_unmodified_upstream
	if (!fork || !setsid) {
		errno = ENOSYS;
		return -1;
	}
#endif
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

#ifdef __wasilibc_unmodified_upstream
	switch(fork()) {
	case 0: break;
	case -1: return -1;
	default: _exit(0);
	}
#else
	/* Waffle: one fork, as glibc and the BSDs do. A threaded continuation-fork
	 * child cannot fork again, and both targets share one daemon(). The
	 * process stays a session leader without a controlling terminal. */
#endif

	return 0;
}
