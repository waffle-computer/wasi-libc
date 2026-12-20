#include "stdio_impl.h"
#include <fcntl.h>
#include <string.h>
#ifndef __wasilibc_unmodified_upstream
#include <wasi/waffle_cancel.h>
#endif

#ifndef __wasilibc_unmodified_upstream
__STDIO_USE_OPS(
	&__wasi_stdio_read_needed,
	&__wasi_stdio_seek_needed,
	&__wasi_stdio_close_needed);
#endif

FILE *__fopen_rb_ca(const char *filename, FILE *f, unsigned char *buf, size_t len)
{
	memset(f, 0, sizeof *f);

#ifdef __wasilibc_unmodified_upstream // WASI has no sys_open
	f->fd = sys_open(filename, O_RDONLY|O_CLOEXEC);
#else
	f->fd = __open_nocancel(filename, O_RDONLY|O_CLOEXEC, 0);
#endif
	if (f->fd < 0) return 0;
#ifdef __wasilibc_unmodified_upstream // WASI has no syscall
	__syscall(SYS_fcntl, f->fd, F_SETFD, FD_CLOEXEC);
#else
	fcntl(f->fd, F_SETFD, FD_CLOEXEC);
#endif

	f->flags = F_NOWR | F_PERM;
	f->buf = buf + UNGET;
	f->buf_size = len - UNGET;
#ifdef __wasilibc_unmodified_upstream
	f->read = __stdio_read;
	f->seek = __stdio_seek;
	f->close = __stdio_close;
#else
	f->ops = __STDIO_OP_FD;
#endif
#if defined(__wasilibc_unmodified_upstream) || defined(_REENTRANT)
	__STDIO_LOCK_RESET(f->lock);
#endif

	return f;
}
