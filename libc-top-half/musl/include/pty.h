#ifndef	_PTY_H
#define	_PTY_H

#ifdef __cplusplus
extern "C" {
#endif

#include <termios.h>
#include <sys/ioctl.h>

int openpty(int *, int *, char *, const struct termios *, const struct winsize *);
int login_tty(int);
#if defined(__wasilibc_unmodified_upstream) || defined(_WAFFLE_CONTINUATION_FORK)
int forkpty(int *, char *, const struct termios *, const struct winsize *);
#endif

#ifdef __cplusplus
}
#endif

#endif
