#define _GNU_SOURCE
#include <fcntl.h>
#include <unistd.h>
#ifndef __wasilibc_unmodified_upstream
#include <errno.h>

/* Waffle: setsid is in waffle-process.o, which waffle-continuation-fork.o
 * reaches weakly, as login_tty does. */
__attribute__((__weak__)) pid_t setsid(void);
#endif

int daemon(int nochdir, int noclose)
{
#ifndef __wasilibc_unmodified_upstream
	if (!setsid) {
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
