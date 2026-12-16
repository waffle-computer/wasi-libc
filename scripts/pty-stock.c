// A link without waffle-continuation-fork.o or waffle-process.o: forkpty and daemon must fail
// with ENOSYS before they open, redirect, change directory or fork anything.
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

#define START_DIR "/work"

static int failures;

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

int main(void) {
  check("chdir to the start directory", chdir(START_DIR) == 0);
  char cwd_before[PATH_MAX], cwd_after[PATH_MAX];
  check("getcwd before", getcwd(cwd_before, sizeof cwd_before) != NULL);
  struct stat out_before, out_after;
  check("fstat stdout before", fstat(STDOUT_FILENO, &out_before) == 0);
  int fd_before = next_fd();

  int master = -1;
  char name[64] = "";
  errno = 0;
  check("forkpty fails with ENOSYS", forkpty(&master, name, NULL, NULL) == -1 && errno == ENOSYS);
  check("forkpty returns no master", master == -1 && name[0] == 0);
  errno = 0;
  check("daemon fails with ENOSYS", daemon(0, 0) == -1 && errno == ENOSYS);

  check("no descriptor was left open", next_fd() == fd_before);
  check("getcwd after", getcwd(cwd_after, sizeof cwd_after) != NULL);
  check("the working directory is unchanged", strcmp(cwd_before, cwd_after) == 0);
  check("fstat stdout after", fstat(STDOUT_FILENO, &out_after) == 0);
  check("stdout was not redirected",
        out_before.st_dev == out_after.st_dev && out_before.st_ino == out_after.st_ino);
  puts(failures ? "pty stock FAIL" : "pty stock ok");
  return failures != 0;
}
