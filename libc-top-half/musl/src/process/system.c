#include <unistd.h>
#include <stdlib.h>
#include <signal.h>
#include <sys/wait.h>
#include <spawn.h>
#include <errno.h>
#ifdef __wasilibc_unmodified_upstream
#include "pthread_impl.h"

extern char **__environ;
#else
#include <pthread.h>

/* Waffle: posix_spawn and waitpid are in waffle-process.o, so libc.a reaches
 * them weakly and links without it. Without them there is no shell, and system
 * fails with ENOSYS before it changes a signal. libc's environ is the one
 * startup fills. */
__attribute__((__weak__)) int posix_spawn(pid_t *__restrict, const char *__restrict,
	const posix_spawn_file_actions_t *, const posix_spawnattr_t *__restrict,
	char *const *__restrict, char *const *__restrict);
__attribute__((__weak__)) pid_t waitpid(pid_t, int *, int);
extern char **environ;
#define __environ environ
#endif

int system(const char *cmd)
{
	pid_t pid;
	sigset_t old, reset;
	struct sigaction sa = { .sa_handler = SIG_IGN }, oldint, oldquit;
	int status = -1, ret;
	posix_spawnattr_t attr;

	pthread_testcancel();

#ifndef __wasilibc_unmodified_upstream
	if (!posix_spawn || !waitpid) {
		if (!cmd) return 0;
		errno = ENOSYS;
		return -1;
	}
#endif
	if (!cmd) return 1;

	sigaction(SIGINT, &sa, &oldint);
	sigaction(SIGQUIT, &sa, &oldquit);
	sigaddset(&sa.sa_mask, SIGCHLD);
	sigprocmask(SIG_BLOCK, &sa.sa_mask, &old);

	sigemptyset(&reset);
	if (oldint.sa_handler != SIG_IGN) sigaddset(&reset, SIGINT);
	if (oldquit.sa_handler != SIG_IGN) sigaddset(&reset, SIGQUIT);
	posix_spawnattr_init(&attr);
	posix_spawnattr_setsigmask(&attr, &old);
	posix_spawnattr_setsigdefault(&attr, &reset);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF|POSIX_SPAWN_SETSIGMASK);
	ret = posix_spawn(&pid, "/bin/sh", 0, &attr,
		(char *[]){"sh", "-c", (char *)cmd, 0}, __environ);
	posix_spawnattr_destroy(&attr);

	if (!ret) while (waitpid(pid, &status, 0)<0 && errno == EINTR);
	sigaction(SIGINT, &oldint, NULL);
	sigaction(SIGQUIT, &oldquit, NULL);
	sigprocmask(SIG_SETMASK, &old, NULL);

	if (ret) errno = ret;
	return status;
}
