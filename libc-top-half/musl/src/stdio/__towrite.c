#include "stdio_impl.h"

#ifndef __wasilibc_unmodified_upstream
/* stdout.c brings the real one. */
__attribute__((__weak__))
hidden void __stdout_begin(FILE *f)
{
	(void)f;
	__builtin_trap();
}
#endif

int __towrite(FILE *f)
{
	f->mode |= f->mode-1;
	if (f->flags & F_NOWR) {
		f->flags |= F_ERR;
		return EOF;
	}
#ifndef __wasilibc_unmodified_upstream
	if (f->ops == __STDIO_OP_STDOUT) __stdout_begin(f);
#endif
	/* Clear read buffer (easier than summoning nasal demons) */
	f->rpos = f->rend = 0;

	/* Activate write through the buffer. */
	f->wpos = f->wbase = f->buf;
	f->wend = f->buf + f->buf_size;

	return 0;
}

hidden void __towrite_needs_stdio_exit()
{
	__stdio_exit_needed();
}
