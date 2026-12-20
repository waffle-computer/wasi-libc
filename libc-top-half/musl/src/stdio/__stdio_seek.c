#ifdef __wasilibc_unmodified_upstream // WASI has no syscall
#else
#include <unistd.h>
#endif
#include "stdio_impl.h"
#include "stdio_impl.h"

#ifndef __wasilibc_unmodified_upstream
hidden const unsigned char __wasi_stdio_seek_needed = 0;
#endif

off_t __stdio_seek(FILE *f, off_t off, int whence)
{
	return __lseek(f->fd, off, whence);
}
