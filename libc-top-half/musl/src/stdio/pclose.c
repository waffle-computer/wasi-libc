#include "stdio_impl.h"
#include <errno.h>
#include <unistd.h>

#ifdef __wasilibc_unmodified_upstream
int pclose(FILE *f)
{
	int status, r;
	pid_t pid = f->pipe_pid;
	fclose(f);
	while ((r=__sys_wait4(pid, &status, 0, 0)) == -EINTR);
	if (r<0) return __syscall_ret(r);
	return status;
}
#else
/* Waffle: waitpid is in waffle-process.o, so libc.a reaches it weakly. Without
 * it no popen stream exists, and pclose fails with ENOSYS before it closes
 * anything. WASI has no raw wait4. */
__attribute__((__weak__)) pid_t waitpid(pid_t, int *, int);

int pclose(FILE *f)
{
	int status, r;
	pid_t pid = f->pipe_pid;
	if (!waitpid) {
		errno = ENOSYS;
		return -1;
	}
	fclose(f);
	while ((r=waitpid(pid, &status, 0)) < 0 && errno == EINTR);
	if (r<0) return -1;
	return status;
}
#endif
