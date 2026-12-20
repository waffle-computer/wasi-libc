#include "stdio_impl.h"

__attribute__((__weak__))
hidden int __stdio_close(FILE *f)
{
	(void)f;
	__builtin_trap();
}

__attribute__((__weak__))
hidden int __wasi_stdio_cookie_close(FILE *f)
{
	(void)f;
	__builtin_trap();
}

hidden int __wasi_stdio_close(FILE *f)
{
	switch (f->ops) {
	case __STDIO_OP_FD:
	case __STDIO_OP_STDOUT:
		return __stdio_close(f);
	case __STDIO_OP_MEM:
	case __STDIO_OP_MEMSTREAM:
	case __STDIO_OP_WMEMSTREAM:
		return 0;
	case __STDIO_OP_COOKIE:
		return __wasi_stdio_cookie_close(f);
	default:
		__builtin_trap();
	}
}
