#ifdef __wasilibc_unmodified_upstream // WASI has no syscall
#else
#include <unistd.h>
#include <wasi/waffle_cancel.h>
#endif
#include "stdio_impl.h"
#include "aio_impl.h"

#if defined(__wasilibc_unmodified_upstream) || defined(_REENTRANT)
static int dummy(int fd)
{
	return fd;
}

weak_alias(dummy, __aio_close);
#else
#define __aio_close(fd) (fd)
#endif

#ifndef __wasilibc_unmodified_upstream
hidden const unsigned char __wasi_stdio_close_needed = 0;
#endif

int __stdio_close(FILE *f)
{
#ifdef __wasilibc_unmodified_upstream // WASI has no syscall
	return syscall(SYS_close, __aio_close(f->fd));
#else
	/* Waffle: never a cancellation point, as musl's raw syscall. */
	return __close_nocancel(__aio_close(f->fd));
#endif
}
