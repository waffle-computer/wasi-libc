// Runs under Wasmtime with no terminal: the guest supplies the calls ttyname_r makes and the
// TTY ioctl hook, then checks what libc asks them and what it reports.
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#include <wasi/waffle_tty.h>

_Static_assert(TIOCGPTLCK == _IOR('T', 0x39, int), "TIOCGPTLCK is _IOR('T', 0x39, int)");
_Static_assert((unsigned)TIOCGPTLCK == 0x80045439u, "TIOCGPTLCK has Linux's value");
_Static_assert((unsigned)TIOCGPTN == _IOR('T', 0x30, unsigned int), "TIOCGPTN encoding");
_Static_assert((unsigned)TIOCSPTLCK == _IOW('T', 0x31, int), "TIOCSPTLCK encoding");
_Static_assert(TIOCGPTPEER == _IO('T', 0x41), "TIOCGPTPEER encoding");
_Static_assert(_IOWR('T', 0x01, int) == 0xc0045401u, "_IOWR sets both direction bits");

enum { SLAVE_FD = 5, STALE_FD = 6, HUNG_UP_FD = 7, CLOSED_FD = 8, LOCKED = 1 };
#define SLAVE_NAME "/dev/pts/3"
#define SLAVE_DEV 0x88
#define SLAVE_INO 0x1003

static int failures;
static char last_link[32];
static uint32_t ioctl_calls, seen_arg;

static void check(const char *what, int ok) {
  if (ok) return;
  printf("FAIL %s (errno %d)\n", what, errno);
  failures++;
}

ssize_t readlink(const char *restrict path, char *restrict buf, size_t size) {
  snprintf(last_link, sizeof last_link, "%s", path);
  if (strcmp(path, "/proc/self/fd/5") && strcmp(path, "/proc/self/fd/6")) {
    errno = ENOENT;
    return -1;
  }
  size_t len = strlen(SLAVE_NAME);
  if (len > size) len = size;
  memcpy(buf, SLAVE_NAME, len);
  return (ssize_t)len;
}

int stat(const char *restrict path, struct stat *restrict st) {
  if (strcmp(path, SLAVE_NAME)) {
    errno = ENOENT;
    return -1;
  }
  memset(st, 0, sizeof *st);
  st->st_dev = SLAVE_DEV;
  st->st_ino = SLAVE_INO;
  st->st_mode = S_IFCHR | 0620;
  return 0;
}

int fstat(int fd, struct stat *st) {
  memset(st, 0, sizeof *st);
  st->st_dev = SLAVE_DEV;
  st->st_ino = fd == SLAVE_FD ? SLAVE_INO : SLAVE_INO + 1;
  st->st_mode = S_IFCHR | 0620;
  return 0;
}

static int32_t settings_of(int32_t fd, uint32_t arg) {
  if (fd == HUNG_UP_FD) return -EIO;
  if (fd == CLOSED_FD) return -EBADF;
  if (fd != SLAVE_FD && fd != STALE_FD) return -ENOTTY;
  memset((void *)(uintptr_t)arg, 0, sizeof(struct termios));
  return 0;
}

int32_t __waffle_tty_ioctl_hook(int32_t fd, uint32_t request, uint32_t arg) {
  if (request == TCGETS) return settings_of(fd, arg);
  if (request != TIOCGPTLCK) return -ENOTTY;
  ioctl_calls++;
  seen_arg = arg;
  if (fd != SLAVE_FD) return -ENOTTY;
  *(int *)(uintptr_t)arg = LOCKED;
  return 0;
}

static int refuses(int fd, int error) {
  errno = 0;
  return isatty(fd) == 0 && errno == error;
}

static void check_isatty(void) {
  check("isatty of a terminal", isatty(SLAVE_FD) == 1);
  check("isatty after a hang-up", refuses(HUNG_UP_FD, EIO));
  check("isatty of a file that is no terminal", refuses(STDOUT_FILENO, ENOTTY));
  check("isatty of a closed descriptor", refuses(CLOSED_FD, EBADF));
}

static void check_ttyname(void) {
  char name[TTY_NAME_MAX];
  check("ttyname_r of a terminal", ttyname_r(SLAVE_FD, name, sizeof name) == 0);
  check("ttyname_r names the link text", strcmp(name, SLAVE_NAME) == 0);
  check("ttyname_r reads /proc/self/fd/N", strcmp(last_link, "/proc/self/fd/5") == 0);
  const char *static_name = ttyname(SLAVE_FD);
  check("ttyname of a terminal", static_name && strcmp(static_name, SLAVE_NAME) == 0);
  check("ttyname_r fits the name and its NUL",
        ttyname_r(SLAVE_FD, name, sizeof SLAVE_NAME) == 0 && strcmp(name, SLAVE_NAME) == 0);
  check("ttyname_r without room for the NUL", ttyname_r(SLAVE_FD, name, strlen(SLAVE_NAME)) == ERANGE);
  check("ttyname_r of a name naming another file", ttyname_r(STALE_FD, name, sizeof name) == ENODEV);
  check("ttyname_r of a non-terminal", ttyname_r(STDOUT_FILENO, name, sizeof name) == ENOTTY);
  errno = 0;
  check("ttyname of a non-terminal", ttyname(STDOUT_FILENO) == NULL && errno == ENOTTY);
}

static void check_lock_ioctl(void) {
  int lock = 0;
  check("TIOCGPTLCK reaches the hook", ioctl(SLAVE_FD, TIOCGPTLCK, &lock) == 0);
  check("TIOCGPTLCK reports the lock", lock == LOCKED);
  check("TIOCGPTLCK passes the int's address", seen_arg == (uint32_t)(uintptr_t)&lock);
  uint32_t before = ioctl_calls;
  errno = 0;
  check("TIOCGPTLCK with a null pointer",
        ioctl(SLAVE_FD, TIOCGPTLCK, (int *)0) == -1 && errno == EFAULT);
  check("a null pointer never reaches the hook", ioctl_calls == before);
}

int main(void) {
  check_isatty();
  check_ttyname();
  check_lock_ioctl();
  puts(failures ? "pty FAIL" : "pty ok");
  return failures != 0;
}
