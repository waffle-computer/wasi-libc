#include "stdio_impl.h"
#include <sys/ioctl.h>
#ifdef __wasilibc_unmodified_upstream // use isatty rather than manual ioctl
#else
#include <__function___isatty.h>
#endif

#ifndef __wasilibc_unmodified_upstream
hidden const unsigned char __wasi_stdio_stdout_write_needed = 0;
__STDIO_USE_OPS(&__wasi_stdio_write_needed);
#endif

size_t __stdout_write(FILE *f, const unsigned char *buf, size_t len)
{
#ifdef __wasilibc_unmodified_upstream // use isatty rather than manual ioctl
	struct winsize wsz;
	f->write = __stdio_write;
#else
	f->ops = __STDIO_OP_FD;
#endif
#ifdef __wasilibc_unmodified_upstream // use isatty rather than manual ioctl
	if (!(f->flags & F_SVB) && __syscall(SYS_ioctl, f->fd, TIOCGWINSZ, &wsz))
#else
	if (!(f->flags & F_SVB) && !__isatty(f->fd))
#endif
		f->lbf = -1;
	return __stdio_write(f, buf, len);
}
