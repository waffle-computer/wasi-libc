#include "stdio_impl.h"

/* The behavior of this function is undefined except when it is the first
 * operation on the stream, so the presence or absence of locking is not
 * observable in a program whose behavior is defined. Thus no locking is
 * performed here. No allocation of buffers is performed, but a buffer
 * provided by the caller is used as long as it is suitably sized.
 *
 * Waffle: stderr is the one standard stream that starts without a buffer. As
 * in glibc, a buffered mode gives it one when the caller passes none, whatever
 * the size argument says, unless an earlier call made it unbuffered or it has
 * been written to. The buffer is static so this cannot fail and links no
 * malloc, and it lives here so only programs that call setvbuf have it. */

static unsigned char stderr_buf[BUFSIZ+UNGET];
static FILE *volatile dummy_file = 0;
weak_alias(dummy_file, __stderr_used);

static int is_fresh_stderr(FILE *f)
{
	return f == __stderr_used && !f->buf_size && !(f->flags & F_SVB) && !f->mode;
}

int setvbuf(FILE *restrict f, char *restrict buf, int type, size_t size)
{
	f->lbf = EOF;

	if (type == _IONBF) {
		f->buf_size = 0;
	} else if (type == _IOLBF || type == _IOFBF) {
		if (buf && size >= UNGET) {
			f->buf = (void *)(buf + UNGET);
			f->buf_size = size - UNGET;
		} else if (!buf && is_fresh_stderr(f)) {
			f->buf = stderr_buf + UNGET;
			f->buf_size = BUFSIZ;
		}
		if (type == _IOLBF && f->buf_size)
			f->lbf = '\n';
	} else {
		return -1;
	}

	f->flags |= F_SVB;

	return 0;
}
