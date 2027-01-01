#include "stdio_impl.h"

#undef stdout

#ifndef __wasilibc_unmodified_upstream
__STDIO_USE_OPS(
	&__wasi_stdio_stdout_write_needed,
	&__wasi_stdio_seek_needed,
	&__wasi_stdio_close_needed);
#endif

static unsigned char buf[STREAM_BUFFER+UNGET];
hidden FILE __stdout_FILE = {
	.buf = buf+UNGET,
	.buf_size = sizeof buf-UNGET,
	.fd = 1,
	.flags = F_PERM | F_NORD,
	.lbf = '\n',
#ifdef __wasilibc_unmodified_upstream
	.write = __stdout_write,
	.seek = __stdio_seek,
	.close = __stdio_close,
#else
	.ops = __STDIO_OP_STDOUT,
#endif
#if defined(__wasilibc_unmodified_upstream) || defined(_REENTRANT)
	.lock = __STDIO_LOCK_INIT,
#endif
};
FILE *const stdout = &__stdout_FILE;
FILE *volatile __stdout_used = &__stdout_FILE;
