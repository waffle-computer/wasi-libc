#ifndef SYS_UIO_H
#define SYS_UIO_H

#include "../../../include/sys/uio.h"

#ifndef __wasilibc_unmodified_upstream
/* Waffle: stdio's reads and writes, never cancellation points (unistd.h). */
hidden ssize_t __readv_nocancel(int, const struct iovec *, int);
hidden ssize_t __writev_nocancel(int, const struct iovec *, int);
#endif

#endif
