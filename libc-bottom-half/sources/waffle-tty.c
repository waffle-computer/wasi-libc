#if defined(__wasip1__)
// Waffle POSIX TTY & PTY library functions over ioctl and runtime_proc.tty_*.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pty.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_tty.h>

_Static_assert(sizeof(struct termios) == 60, "struct termios must be 60 bytes");
_Static_assert(offsetof(struct termios, c_iflag) == 0, "c_iflag offset");
_Static_assert(offsetof(struct termios, c_oflag) == 4, "c_oflag offset");
_Static_assert(offsetof(struct termios, c_cflag) == 8, "c_cflag offset");
_Static_assert(offsetof(struct termios, c_lflag) == 12, "c_lflag offset");
_Static_assert(offsetof(struct termios, c_line) == 16, "c_line offset");
_Static_assert(offsetof(struct termios, c_cc) == 17, "c_cc offset");
_Static_assert(offsetof(struct termios, __c_ispeed) == 52, "__c_ispeed offset");
_Static_assert(offsetof(struct termios, __c_ospeed) == 56, "__c_ospeed offset");
_Static_assert(sizeof(struct winsize) == 8, "struct winsize must be 8 bytes");
_Static_assert(offsetof(struct winsize, ws_row) == 0, "ws_row offset");
_Static_assert(offsetof(struct winsize, ws_col) == 2, "ws_col offset");
_Static_assert(offsetof(struct winsize, ws_xpixel) == 4, "ws_xpixel offset");
_Static_assert(offsetof(struct winsize, ws_ypixel) == 6, "ws_ypixel offset");

// setsid lives in waffle-process.o; keep weak so login_tty still links if
// waffle-process.o is absent.
__attribute__((__weak__)) extern pid_t setsid(void);

static int translate_openpt_flags(int oflags, uint32_t *out_flags) {
  const int allowed = O_RDONLY | O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC;
  if ((oflags & ~allowed) != 0) {
    errno = EINVAL;
    return -1;
  }
  int acc = oflags & (O_RDONLY | O_WRONLY);
  if (acc == 0) {
    errno = EINVAL;
    return -1;
  }
  uint32_t flags = 0;
  if ((oflags & O_CLOEXEC) != 0)
    flags |= __WAFFLE_TTY_OPEN_CLOEXEC;
  if ((oflags & O_NONBLOCK) != 0)
    flags |= __WAFFLE_TTY_OPEN_NONBLOCK;
  if ((oflags & O_NOCTTY) != 0)
    flags |= __WAFFLE_TTY_OPEN_NOCTTY;
  if (acc == O_RDONLY)
    flags |= __WAFFLE_TTY_OPEN_RDONLY;
  else if (acc == O_WRONLY)
    flags |= __WAFFLE_TTY_OPEN_WRONLY;
  *out_flags = flags;
  return 0;
}

int tcdrain(int fd) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer, ioctl(fd, TCSBRK, 1));
}

int tcgetwinsize(int fd, struct winsize *wsz) {
  return ioctl(fd, TIOCGWINSZ, wsz);
}

int tcsetwinsize(int fd, const struct winsize *wsz) {
  return ioctl(fd, TIOCSWINSZ, wsz);
}

pid_t tcgetpgrp(int fd) {
  int pgrp = 0;
  if (ioctl(fd, TIOCGPGRP, &pgrp) < 0)
    return -1;
  return (pid_t)pgrp;
}

int tcsetpgrp(int fd, pid_t pgrp) {
  int p = (int)pgrp;
  return ioctl(fd, TIOCSPGRP, &p);
}

int posix_openpt(int oflags) {
  uint32_t flags = 0;
  if (translate_openpt_flags(oflags, &flags) < 0)
    return -1;
  if (!__waffle_tty_openpt_hook) {
    errno = ENOSYS;
    return -1;
  }
  int32_t fd = -1;
  int32_t res = __waffle_tty_openpt_hook(flags, &fd);
  if (res < 0) {
    errno = -res;
    return -1;
  }
  return fd;
}

int grantpt(int fd) {
  unsigned int pty = 0;
  if (ioctl(fd, TIOCGPTN, &pty) < 0) {
    if (errno == ENOTTY)
      errno = EINVAL;
    return -1;
  }
  return 0;
}

int unlockpt(int fd) {
  int unlock = 0;
  if (ioctl(fd, TIOCSPTLCK, &unlock) < 0) {
    if (errno == ENOTTY)
      errno = EINVAL;
    return -1;
  }
  return 0;
}

int ptsname_r(int fd, char *buf, size_t len) {
  unsigned int pty = 0;
  if (!buf) {
    errno = EINVAL;
    return EINVAL;
  }
  if (ioctl(fd, TIOCGPTN, &pty) < 0)
    return errno;
  int needed = snprintf(buf, len, "/dev/pts/%u", pty);
  if (needed < 0)
    return errno;
  if ((size_t)needed >= len) {
    errno = ERANGE;
    return ERANGE;
  }
  return 0;
}

char *ptsname(int fd) {
  static char buf[32];
  int err = ptsname_r(fd, buf, sizeof(buf));
  if (err != 0) {
    errno = err;
    return NULL;
  }
  return buf;
}

int openpty(int *amaster, int *aslave, char *name,
            const struct termios *termp, const struct winsize *winp) {
  int master = posix_openpt(O_RDWR | O_NOCTTY);
  if (master < 0)
    return -1;
  int slave = -1;
  if (grantpt(master) < 0 || unlockpt(master) < 0)
    goto fail;
  char nbuf[32];
  if (name && ptsname_r(master, nbuf, sizeof(nbuf)) != 0)
    goto fail;
  slave = ioctl(master, TIOCGPTPEER, O_RDWR | O_NOCTTY);
  if (slave < 0)
    goto fail;
  if (termp && tcsetattr(slave, TCSANOW, termp) < 0)
    goto fail;
  if (winp && ioctl(slave, TIOCSWINSZ, winp) < 0)
    goto fail;
  if (name)
    strcpy(name, nbuf);
  *amaster = master;
  *aslave = slave;
  return 0;
fail: {
  int saved = errno;
  if (slave >= 0)
    __close_nocancel(slave);
  __close_nocancel(master);
  errno = saved;
  return -1;
}
}

int login_tty(int fd) {
  if (setsid)
    (void)setsid();
  if (ioctl(fd, TIOCSCTTY, 0) < 0)
    return -1;
  if (dup2(fd, 0) < 0 || dup2(fd, 1) < 0 || dup2(fd, 2) < 0)
    return -1;
  if (fd > 2)
    __close_nocancel(fd);
  return 0;
}
#endif
