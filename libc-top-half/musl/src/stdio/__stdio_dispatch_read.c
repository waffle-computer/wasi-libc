#include "stdio_impl.h"

__attribute__((__weak__))
hidden size_t __stdio_read(FILE *f, unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_string_read(FILE *f, unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_wstring_read(FILE *f, unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_wcsto_read(FILE *f, unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_mem_read(FILE *f, unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_cookie_read(FILE *f, unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

hidden size_t __wasi_stdio_read(FILE *f, unsigned char *buf, size_t len)
{
	switch (f->ops) {
	case __STDIO_OP_FD:
		return __stdio_read(f, buf, len);
	case __STDIO_OP_STRING:
		return __wasi_stdio_string_read(f, buf, len);
	case __STDIO_OP_WSTRING:
		return __wasi_stdio_wstring_read(f, buf, len);
	case __STDIO_OP_WCSTO:
		return __wasi_stdio_wcsto_read(f, buf, len);
	case __STDIO_OP_MEM:
		return __wasi_stdio_mem_read(f, buf, len);
	case __STDIO_OP_COOKIE:
		return __wasi_stdio_cookie_read(f, buf, len);
	default:
		__builtin_trap();
	}
}
