#include "stdio_impl.h"

int ungetc(int c, FILE *f)
{
	if (c == EOF) return c;

	FLOCK(f);

	int nothing_read = !f->rpos;
	if (nothing_read) __toread(f);
	if (!f->rpos || f->rpos <= f->buf - UNGET) {
		FUNLOCK(f);
		return EOF;
	}

	/* For fflush. A character that was just read only goes back, as in glibc. */
	int was_read = !nothing_read && f->rpos > f->buf
		&& f->rpos[-1] == (unsigned char)c;
	if (f->rpos >= f->pushed_end && !was_read) f->pushed_end = f->rpos;

	*--f->rpos = c;
	f->flags &= ~F_EOF;

	FUNLOCK(f);
	return (unsigned char)c;
}
