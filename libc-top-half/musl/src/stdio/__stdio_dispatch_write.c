#include "stdio_impl.h"

__attribute__((__weak__))
hidden size_t __stdio_write(FILE *f, const unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __stdout_write(FILE *f, const unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_sn_write(FILE *f, const unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_sw_write(FILE *f, const unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_mem_write(FILE *f, const unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_memstream_write(FILE *f, const unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_wmemstream_write(FILE *f, const unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

__attribute__((__weak__))
hidden size_t __wasi_stdio_cookie_write(FILE *f, const unsigned char *buf, size_t len)
{
	(void)f;
	(void)buf;
	(void)len;
	__builtin_trap();
}

hidden size_t __wasi_stdio_write(FILE *f, const unsigned char *buf, size_t len)
{
	switch (f->ops) {
	case __STDIO_OP_FD:
		return __stdio_write(f, buf, len);
	case __STDIO_OP_STDOUT:
		return __stdout_write(f, buf, len);
	case __STDIO_OP_SN:
		return __wasi_stdio_sn_write(f, buf, len);
	case __STDIO_OP_SW:
		return __wasi_stdio_sw_write(f, buf, len);
	case __STDIO_OP_MEM:
		return __wasi_stdio_mem_write(f, buf, len);
	case __STDIO_OP_MEMSTREAM:
		return __wasi_stdio_memstream_write(f, buf, len);
	case __STDIO_OP_WMEMSTREAM:
		return __wasi_stdio_wmemstream_write(f, buf, len);
	case __STDIO_OP_COOKIE:
		return __wasi_stdio_cookie_write(f, buf, len);
	default:
		__builtin_trap();
	}
}
