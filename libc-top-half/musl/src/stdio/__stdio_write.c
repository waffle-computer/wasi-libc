#include "stdio_impl.h"
#include <sys/uio.h>
#ifndef __wasilibc_unmodified_upstream
#include <limits.h>
#include <string.h>
#include <wasi/waffle_cancel.h>
#endif

#ifndef __wasilibc_unmodified_upstream
hidden const unsigned char __wasi_stdio_write_needed = 0;
#endif

#ifdef __wasilibc_unmodified_upstream
size_t __stdio_write(FILE *f, const unsigned char *buf, size_t len)
#else
/* Writes the buffer and buf behind it, all of it. */
static size_t write_all(FILE *f, const unsigned char *buf, size_t len)
#endif
{
	struct iovec iovs[2] = {
		{ .iov_base = f->wbase, .iov_len = f->wpos-f->wbase },
		{ .iov_base = (void *)buf, .iov_len = len }
	};
	struct iovec *iov = iovs;
	size_t rem = iov[0].iov_len + iov[1].iov_len;
	int iovcnt = 2;
	ssize_t cnt;

	if (!iov->iov_len) {
		iov++;
		iovcnt--;
	}
	for (;;) {
#ifdef __wasilibc_unmodified_upstream // WASI has no syscall
		cnt = syscall(SYS_writev, f->fd, iov, iovcnt);
#else
		/* Waffle: never a cancellation point, as musl's raw syscall. */
		cnt = __writev_nocancel(f->fd, iov, iovcnt);
#endif
		if (cnt == rem) {
			f->wend = f->buf + f->buf_size;
			f->wpos = f->wbase = f->buf;
			return len;
		}
		if (cnt < 0) {
			f->wpos = f->wbase = f->wend = 0;
			f->flags |= F_ERR;
			return iovcnt == 2 ? 0 : len-iov[0].iov_len;
		}
		rem -= cnt;
		if (cnt > iov[0].iov_len) {
			cnt -= iov[0].iov_len;
			iov++; iovcnt--;
		}
		iov[0].iov_base = (char *)iov[0].iov_base + cnt;
		iov[0].iov_len -= cnt;
	}
}

#ifndef __wasilibc_unmodified_upstream
/* Waffle: upstream sends what doesn't fit along with the full buffer, 4097
 * bytes for a putc. A pipe takes PIPE_BUF bytes, 4096, in one piece and can mix
 * more with what other programs write to it. So fill the buffer and send just
 * that, as glibc does. Of the rest, whole buffers go out directly, and what is
 * left starts the next buffer, unless the stream is line buffered. The small
 * buffer that vfprintf lends an unbuffered stream is no reason to cut a text. */
size_t __stdio_write(FILE *f, const unsigned char *buf, size_t len)
{
	size_t pending = f->wpos - f->wbase, room = f->buf + f->buf_size - f->wpos;
	if (len <= room || pending + len <= PIPE_BUF || f->buf_size < BUFSIZ)
		return write_all(f, buf, len);

	size_t left = len;
	if (pending) {
		memcpy(f->wpos, buf, room);
		f->wpos += room;
		write_all(f, 0, 0);
		if (!f->wpos) return 0;
		buf += room;
		left -= room;
	}

	size_t tail = f->lbf < 0 ? left % f->buf_size : 0, direct = left - tail;
	if (direct) {
		size_t sent = write_all(f, buf, direct);
		if (sent < direct) return len - left + sent;
	}
	memcpy(f->wpos, buf + direct, tail);
	f->wpos += tail;
	return len;
}
#endif
