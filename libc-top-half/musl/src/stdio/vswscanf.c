#include "stdio_impl.h"
#include <wchar.h>

#ifdef __wasilibc_unmodified_upstream
static size_t wstring_read(FILE *f, unsigned char *buf, size_t len)
#else
hidden size_t __wasi_stdio_wstring_read(FILE *f, unsigned char *buf, size_t len)
#endif
{
	const wchar_t *src = f->cookie;
	size_t k;

	if (!src) return 0;

	k = wcsrtombs((void *)f->buf, &src, f->buf_size, 0);
	if (k==(size_t)-1) {
		f->rpos = f->rend = 0;
		return 0;
	}

	f->rpos = f->buf;
	f->rend = f->buf + k;
	f->cookie = (void *)src;

	if (!len || !k) return 0;

	*buf = *f->rpos++;
	return 1;
}

int vswscanf(const wchar_t *restrict s, const wchar_t *restrict fmt, va_list ap)
{
	unsigned char buf[256];
	FILE f = {
		.buf = buf, .buf_size = sizeof buf,
		.cookie = (void *)s,
#ifdef __wasilibc_unmodified_upstream
		.read = wstring_read,
#else
		.ops = __STDIO_OP_WSTRING,
#endif
#if defined(__wasilibc_unmodified_upstream) || defined(_REENTRANT)
		.lock = __STDIO_LOCK_INIT
#endif
	};
	return vfwscanf(&f, fmt, ap);
}

weak_alias(vswscanf,__isoc99_vswscanf);
