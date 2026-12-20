#include "stdio_impl.h"

#ifndef __wasilibc_unmodified_upstream
__STDIO_USE_OPS(&__wasi_stdio_write_needed);
#endif

int vdprintf(int fd, const char *restrict fmt, va_list ap)
{
	FILE f = {
		.fd = fd, .lbf = EOF,
#ifdef __wasilibc_unmodified_upstream
		.write = __stdio_write,
#else
		.ops = __STDIO_OP_FD,
#endif
		.buf = (void *)fmt, .buf_size = 0,
#if defined(__wasilibc_unmodified_upstream) || defined(_REENTRANT)
		.lock = __STDIO_LOCK_INIT,
#endif
	};
	return vfprintf(&f, fmt, ap);
}
