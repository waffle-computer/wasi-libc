#include "stdio_impl.h"
#include <string.h>

#ifdef __wasilibc_unmodified_upstream
static size_t string_read(FILE *f, unsigned char *buf, size_t len)
#else
hidden size_t __wasi_stdio_string_read(FILE *f, unsigned char *buf, size_t len)
#endif
{
	char *src = f->cookie;
	size_t k = len+256;
	char *end = memchr(src, 0, k);
	if (end) k = end-src;
	if (k < len) len = k;
	memcpy(buf, src, len);
	f->rpos = (void *)(src+len);
	f->rend = (void *)(src+k);
	f->cookie = src+k;
	return len;
}

int vsscanf(const char *restrict s, const char *restrict fmt, va_list ap)
{
	FILE f = {
		.buf = (void *)s, .cookie = (void *)s,
#ifdef __wasilibc_unmodified_upstream
		.read = string_read,
#else
		.ops = __STDIO_OP_STRING,
#endif
#if defined(__wasilibc_unmodified_upstream) || defined(_REENTRANT)
		.lock = __STDIO_LOCK_INIT
#endif
	};
	return vfscanf(&f, fmt, ap);
}

weak_alias(vsscanf,__isoc99_vsscanf);
