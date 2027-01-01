#include "stdio_impl.h"
#ifdef __wasilibc_unmodified_upstream
#include <sys/ioctl.h>

size_t __stdout_write(FILE *f, const unsigned char *buf, size_t len)
{
	struct winsize wsz;
	f->write = __stdio_write;
	if (!(f->flags & F_SVB) && __syscall(SYS_ioctl, f->fd, TIOCGWINSZ, &wsz))
		f->lbf = -1;
	return __stdio_write(f, buf, len);
}
#else
#include <errno.h>
#include <__function___isatty.h>

hidden const unsigned char __wasi_stdio_stdout_begin_needed = 0;
__STDIO_USE_OPS(&__wasi_stdio_write_needed);

/* Waffle: stdout is line buffered only on a terminal. Upstream finds that out
 * in the first write, which the first newline causes, so the first line never
 * waits. As in glibc this runs before the first output goes into the buffer. */
void __stdout_begin(FILE *f)
{
	int saved = errno;
	f->ops = __STDIO_OP_FD;
	if (!(f->flags & F_SVB) && !__isatty(f->fd)) f->lbf = EOF;
	errno = saved;
}
#endif
