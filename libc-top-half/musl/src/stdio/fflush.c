#include "stdio_impl.h"
#include <errno.h>
#include <wasi/webp2_stdio.h>

/* stdin.c, stdout.c and stderr.c override these if linked */
static FILE *volatile dummy = 0;
weak_alias(dummy, __stdin_used);
weak_alias(dummy, __stdout_used);
weak_alias(dummy, __stderr_used);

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
	if (f->rpos != f->rend && __wasi_stdio_seek(f, f->rpos-f->rend, SEEK_CUR) < 0) {
		int error = errno;
		/* What ungetc put before the start of a file goes, as in glibc
		 * since 2.42. Elsewhere it may be input that was read, so it stays. */
		if (f->flags & F_PUSHED && __wasi_stdio_seek(f, 0, SEEK_CUR) == 0)
			f->rpos = f->rend;
		errno = error;
		FUNLOCK(f);
		return error == ESPIPE ? 0 : EOF;
	}

	/* Clear read and write modes */
	f->wpos = f->wbase = f->wend = 0;
	f->rpos = f->rend = 0;

#ifdef __webp2__
	__wasilibc_webp2_fflush(f->fd);
#endif

	FUNLOCK(f);
	return 0;
}

weak_alias(fflush, fflush_unlocked);
