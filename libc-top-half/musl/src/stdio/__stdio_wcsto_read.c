#include "stdio_impl.h"
#include <string.h>
#include <wchar.h>

/* Shared reader for wcstol and wcstod pseudo-FILEs. It assumes len is 1
 * and non-ASCII characters only act as terminators. */

hidden size_t __wasi_stdio_wcsto_read(FILE *f, unsigned char *buf, size_t len)
{
	size_t i;
	const wchar_t *wcs = f->cookie;

	if (!wcs[0]) wcs = L"@";
	for (i = 0; i < f->buf_size && wcs[i]; i++)
		f->buf[i] = wcs[i] < 128 ? wcs[i] : '@';
	f->rpos = f->buf;
	f->rend = f->buf + i;
	f->cookie = (void *)(wcs + i);

	if (i && len) {
		*buf = *f->rpos++;
		return 1;
	}
	return 0;
}

hidden void __wasi_stdio_wcsto_init(FILE *f, unsigned char *buf, size_t size, const void *wcs)
{
	memset(f, 0, sizeof *f);
	f->rpos = f->rend = f->buf = buf + 4;
	f->buf_size = size - 4;
#if defined(__wasilibc_unmodified_upstream) || defined(_REENTRANT)
	__STDIO_LOCK_RESET(f->lock);
#endif
	f->ops = __STDIO_OP_WCSTO;
	f->cookie = (void *)wcs;
}
