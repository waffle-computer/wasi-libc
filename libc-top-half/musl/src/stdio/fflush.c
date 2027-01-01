#include "stdio_impl.h"
#include <errno.h>
#include <wasi/webp2_stdio.h>

/* stdin.c, stdout.c and stderr.c override these if linked */
static FILE *volatile dummy = 0;
weak_alias(dummy, __stdin_used);
weak_alias(dummy, __stdout_used);
weak_alias(dummy, __stderr_used);

/* ungetc can push back more than was read from the start of a file, and that has
 * no position. It goes, and the file is read from its start, as in glibc. Any
 * other input stays. So does what was pushed back to a pipe, unlike in glibc:
 * the buffer doesn't show which characters those are. */
static int restart(FILE *f)
{
	off_t pos = __wasi_stdio_seek(f, 0, SEEK_CUR);
	return pos >= 0 && pos < f->rend - f->rpos
		&& __wasi_stdio_seek(f, 0, SEEK_SET) == 0;
}

int fflush(FILE *f)
{
	if (!f) {
		int r = 0;
		if (__stdout_used) r |= fflush(__stdout_used);
		if (__stderr_used) r |= fflush(__stderr_used);

		/* Not the unread input of a cookie stream: its seek function may
		 * open or close a stream, and the list is locked here. */
		for (f=*__ofl_lock(); f; f=f->next) {
			FLOCK(f);
			int unread = f->rpos != f->rend && f->ops != __STDIO_OP_COOKIE;
			if (f->wpos != f->wbase || unread) r |= fflush(f);
			FUNLOCK(f);
		}
		__ofl_unlock();

		/* Last, because another thread may hold it until input comes, and
		 * that input may be the answer to a question in stdout. */
		if (__stdin_used) r |= fflush(__stdin_used);

		return r;
	}

	FLOCK(f);

	/* If writing, flush output */
	if (f->wpos != f->wbase) {
		__wasi_stdio_write(f, 0, 0);
		if (!f->wpos) {
			FUNLOCK(f);
			return EOF;
		}
	}

	/* If reading, sync position, per POSIX. If that fails, the input in the
	 * buffer can't be read from the file again, so it stays. That is no error
	 * for a pipe, a socket or a terminal, which have no position. */
	int r = 0;
	if (f->rpos != f->rend && __wasi_stdio_seek(f, f->rpos-f->rend, SEEK_CUR) < 0) {
		r = errno == ESPIPE ? 0 : EOF;
		if (errno != EINVAL || !restart(f)) {
			FUNLOCK(f);
			return r;
		}
	}

	/* Clear read and write modes */
	f->wpos = f->wbase = f->wend = 0;
	f->rpos = f->rend = 0;

#ifdef __webp2__
	__wasilibc_webp2_fflush(f->fd);
#endif

	FUNLOCK(f);
	return r;
}

weak_alias(fflush, fflush_unlocked);
