#include "stdio_impl.h"

#undef stderr

#ifndef __wasilibc_unmodified_upstream
__STDIO_USE_OPS(
	&__wasi_stdio_write_needed,
	&__wasi_stdio_seek_needed,
	&__wasi_stdio_close_needed);
#endif

static unsigned char buf[UNGET];
hidden FILE __stderr_FILE = {
	.buf = buf+UNGET,
	.buf_size = 0,
	.fd = 2,
	.flags = F_PERM | F_NORD,
	.lbf = -1,
#ifdef __wasilibc_unmodified_upstream
	.write = __stdio_write,
	.seek = __stdio_seek,
	.close = __stdio_close,
#else
	.ops = __STDIO_OP_FD,
#endif
#if defined(__wasilibc_unmodified_upstream) || defined(_REENTRANT)
	.lock = __STDIO_LOCK_INIT,
#endif
};
FILE *const stderr = &__stderr_FILE;
FILE *volatile __stderr_used = &__stderr_FILE;
