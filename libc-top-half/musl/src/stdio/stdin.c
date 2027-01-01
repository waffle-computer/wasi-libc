#include "stdio_impl.h"

#undef stdin

#ifndef __wasilibc_unmodified_upstream
__STDIO_USE_OPS(
	&__wasi_stdio_read_needed,
	&__wasi_stdio_seek_needed,
	&__wasi_stdio_close_needed);
#endif

static unsigned char buf[STREAM_BUFFER+UNGET];
hidden FILE __stdin_FILE = {
	.buf = buf+UNGET,
	.buf_size = sizeof buf-UNGET,
	.fd = 0,
	.flags = F_PERM | F_NOWR,
#ifdef __wasilibc_unmodified_upstream
	.read = __stdio_read,
	.seek = __stdio_seek,
	.close = __stdio_close,
#else
	.ops = __STDIO_OP_FD,
#endif
#if defined(__wasilibc_unmodified_upstream) || defined(_REENTRANT)
	.lock = __STDIO_LOCK_INIT,
#endif
};
FILE *const stdin = &__stdin_FILE;
FILE *volatile __stdin_used = &__stdin_FILE;
