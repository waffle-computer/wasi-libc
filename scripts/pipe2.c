// pipe2's flags. The guest wraps the three calls pipe2 makes, so it needs no
// kernel, and records them.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <wasi/api.h>

#define READ_END 11
#define WRITE_END 12
#define UNTOUCHED -7

static char calls[128];
static int create_result, refused_end;

static void record(const char *call, int argument) {
  size_t used = strlen(calls);
  snprintf(calls + used, sizeof calls - used, "%s %d;", call, argument);
}

int32_t __wrap___waffle_rp_pipe2(int32_t *fds, uint32_t flags) {
  record("create", (int)flags);
  fds[0] = READ_END;
  fds[1] = WRITE_END;
  return create_result;
}

__wasi_errno_t __wrap___wasi_fd_fdstat_set_flags(__wasi_fd_t fd, __wasi_fdflags_t flags) {
  if (flags != __WASI_FDFLAGS_NONBLOCK) record("flags", flags);
  record("nonblocking", (int)fd);
  return (int)fd == refused_end ? EIO : 0;
}

int __wrap___close_nocancel(int fd) {
  record("close", fd);
  errno = EBADF;
  return -1;
}

static int failures;

static void expect(const char *name, int flags, int error, const char *wanted) {
  int fd[2] = {UNTOUCHED, UNTOUCHED};
  calls[0] = 0;
  errno = 0;
  int result = pipe2(fd, flags);
  int ends = result == 0 ? fd[0] == READ_END && fd[1] == WRITE_END
                         : fd[0] == UNTOUCHED && fd[1] == UNTOUCHED;
  if (result == (error ? -1 : 0) && errno == error && ends && !strcmp(calls, wanted)) return;
  printf("FAIL: %s: returned %d, errno %d, calls %s\n", name, result, errno, calls);
  failures++;
}

int main(void) {
  expect("no flags", 0, 0, "create 0;");
  expect("O_CLOEXEC", O_CLOEXEC, 0, "create 1;");
  expect("O_NONBLOCK", O_NONBLOCK, 0, "create 0;nonblocking 11;nonblocking 12;");
  expect("O_CLOEXEC|O_NONBLOCK", O_CLOEXEC | O_NONBLOCK, 0,
         "create 1;nonblocking 11;nonblocking 12;");
  for (unsigned bit = 1; bit; bit <<= 1)
    if (!(bit & (O_CLOEXEC | O_NONBLOCK)))
      expect("another flag", (int)bit | O_NONBLOCK, EINVAL, "");

  create_result = -EMFILE;
  expect("no free descriptor", O_NONBLOCK, EMFILE, "create 0;");
  create_result = 0;
  refused_end = READ_END;
  expect("read end refused", O_NONBLOCK, EIO, "create 0;nonblocking 11;close 11;close 12;");
  refused_end = WRITE_END;
  expect("write end refused", O_NONBLOCK, EIO,
         "create 0;nonblocking 11;nonblocking 12;close 11;close 12;");
  if (!failures) puts("pipe2 ok");
  return failures != 0;
}
