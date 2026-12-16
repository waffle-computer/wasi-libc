// The guest supplies fork() and setsid() but not waitpid(): daemon() must leave the working
// directory and stdio alone when fork() fails, and forkpty() must fail with ENOSYS before it
// opens a terminal or forks, since its error path needs waitpid(). The guest also supplies the
// terminal open hook, which must never be called.
#define _GNU_SOURCE
#define _WAFFLE_CONTINUATION_FORK
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pty.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasi/waffle_tty.h>

#define START_DIR "/work"

static int failures, fork_calls, setsid_calls, openpt_calls, fork_errno;

int32_t __waffle_tty_openpt_hook(uint32_t flags, int32_t *out_fd) {
  (void)flags;
  (void)out_fd;
  openpt_calls++;
  return -ENOSYS;
}

pid_t fork(void) {
  fork_calls++;
  errno = fork_errno;
  return -1;
}

enum { GUEST_SESSION = 1 };

pid_t setsid(void) {
  setsid_calls++;
  return GUEST_SESSION;
}

static void check(const char *what, int ok) {
  if (ok) return;
  printf("FAIL %s (errno %d)\n", what, errno);
  failures++;
}

static int next_fd(void) {
  int fd = open(START_DIR, O_RDONLY | O_DIRECTORY);
  if (fd >= 0) close(fd);
  return fd;
}

static void check_daemon(int error) {
  char cwd[PATH_MAX];
  struct stat out_before, out_after;
  check("fstat stdout before", fstat(STDOUT_FILENO, &out_before) == 0);
  int fd_before = next_fd();
  fork_errno = error;
  fork_calls = setsid_calls = 0;
  errno = 0;
  check("daemon reports the fork error", daemon(0, 0) == -1 && errno == error);
  check("daemon tried to fork once", fork_calls == 1);
  check("daemon did not call setsid", setsid_calls == 0);
  check("the working directory is unchanged",
        getcwd(cwd, sizeof cwd) != NULL && strcmp(cwd, START_DIR) == 0);
  check("fstat stdout after", fstat(STDOUT_FILENO, &out_after) == 0);
  check("stdout was not redirected",
        out_before.st_dev == out_after.st_dev && out_before.st_ino == out_after.st_ino);
  check("no descriptor was left open", next_fd() == fd_before);
}

static void check_forkpty(void) {
  int master = -1;
  char name[64] = "";
  int fd_before = next_fd();
  fork_calls = 0;
  errno = 0;
  check("forkpty without waitpid fails with ENOSYS",
        forkpty(&master, name, NULL, NULL) == -1 && errno == ENOSYS);
  check("forkpty without waitpid opened no terminal", openpt_calls == 0);
  check("forkpty without waitpid did not fork", fork_calls == 0);
  check("forkpty returns no master", master == -1 && name[0] == 0);
  check("forkpty left no descriptor open", next_fd() == fd_before);
}

int main(void) {
  check("chdir to the start directory", chdir(START_DIR) == 0);
  check_daemon(ENOSYS);
  check_daemon(EAGAIN);
  check_daemon(ENOMEM);
  check_forkpty();
  puts(failures ? "pty fork-fail FAIL" : "pty fork-fail ok");
  return failures != 0;
}
