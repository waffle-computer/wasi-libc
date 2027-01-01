#include "stdio_impl.h"

static FILE *volatile dummy_file = 0;
weak_alias(dummy_file, __stdin_used);
weak_alias(dummy_file, __stdout_used);
weak_alias(dummy_file, __stderr_used);

static void write_waiting(FILE *f)
{
	if (!f) return;
	FLOCK(f);
	if (f->wpos != f->wbase) __wasi_stdio_write(f, 0, 0);
	FUNLOCK(f);
}

/* Another thread may go on with the stream until the program ends. Nothing
 * may wait in the buffer from here on, so the stream loses it, as in glibc. */
static void finish_file(FILE *f)
{
	if (!f) return;
	FLOCK(f);
	if (f->wpos != f->wbase) __wasi_stdio_write(f, 0, 0);
	if (f->rpos != f->rend && __wasi_stdio_seek(f, f->rpos-f->rend, SEEK_CUR) >= 0)
		f->rpos = f->rend = 0;
	f->wpos = f->wbase = f->wend = 0;
	f->buf_size = 0;
	FUNLOCK(f);
}

/* No stream stays locked. Another thread may hold stdin until input comes, and
 * need any other stream before it releases stdin, or the other way round. */
void __stdio_exit(void)
{
	FILE *f;

	/* What waits now goes out before the wait for stdin. */
	for (f=*__ofl_lock(); f; f=f->next) write_waiting(f);
	__ofl_unlock();
	write_waiting(__stdout_used);
	write_waiting(__stderr_used);

	finish_file(__stdin_used);
	for (f=*__ofl_lock(); f; f=f->next) finish_file(f);
	__ofl_unlock();
	finish_file(__stdout_used);
	finish_file(__stderr_used);
}

weak_alias(__stdio_exit, __stdio_exit_needed);
