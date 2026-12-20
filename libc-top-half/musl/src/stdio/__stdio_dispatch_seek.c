#include "stdio_impl.h"

__attribute__((__weak__))
hidden off_t __stdio_seek(FILE *f, off_t off, int whence)
{
	(void)f;
	(void)off;
	(void)whence;
	__builtin_trap();
}

__attribute__((__weak__))
hidden off_t __wasi_stdio_mem_seek(FILE *f, off_t off, int whence)
{
	(void)f;
	(void)off;
	(void)whence;
	__builtin_trap();
}

__attribute__((__weak__))
hidden off_t __wasi_stdio_memstream_seek(FILE *f, off_t off, int whence)
{
	(void)f;
	(void)off;
	(void)whence;
	__builtin_trap();
}

__attribute__((__weak__))
hidden off_t __wasi_stdio_wmemstream_seek(FILE *f, off_t off, int whence)
{
	(void)f;
	(void)off;
	(void)whence;
	__builtin_trap();
}

__attribute__((__weak__))
hidden off_t __wasi_stdio_cookie_seek(FILE *f, off_t off, int whence)
{
	(void)f;
	(void)off;
	(void)whence;
	__builtin_trap();
}

hidden off_t __wasi_stdio_seek(FILE *f, off_t off, int whence)
{
	switch (f->ops) {
	case __STDIO_OP_FD:
	case __STDIO_OP_STDOUT:
		return __stdio_seek(f, off, whence);
	case __STDIO_OP_MEM:
		return __wasi_stdio_mem_seek(f, off, whence);
	case __STDIO_OP_MEMSTREAM:
		return __wasi_stdio_memstream_seek(f, off, whence);
	case __STDIO_OP_WMEMSTREAM:
		return __wasi_stdio_wmemstream_seek(f, off, whence);
	case __STDIO_OP_COOKIE:
		return __wasi_stdio_cookie_seek(f, off, whence);
	default:
		__builtin_trap();
	}
}
