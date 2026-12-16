// Path-only opens without the Waffle profile. A stock host gets a Preview 1
// open without data rights, so a directory opened with O_PATH still serves as
// an *at directory, and portable O_PATH|O_RDONLY code still opens.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#define FORGED_PATH_OFLAG 0x80000

static int failures;

static void check(const char *what, int ok) {
  if (!ok) {
    printf("FAIL %s: errno %d\n", what, errno);
    failures++;
  }
}

int main(void) {
  int dir = open("/w/dir", O_PATH | O_DIRECTORY | O_CLOEXEC);
  check("open dir O_PATH", dir >= 0);
  struct stat st;
  check("fstat dir", fstat(dir, &st) == 0 && S_ISDIR(st.st_mode));
  int child = openat(dir, "g", O_RDONLY);
  check("openat through O_PATH dir", child >= 0);
  close(child);

  int file = open("/w/f", O_PATH | O_RDONLY | O_CREAT | O_DIRECTORY, 0600);
  check("O_PATH|O_CREAT|O_DIRECTORY on a file is ENOTDIR", file == -1 && errno == ENOTDIR);
  file = open("/w/f", O_PATH | O_RDONLY | O_CREAT, 0600);
  check("O_PATH|O_RDONLY|O_CREAT", file >= 0);
  check("fstat file", fstat(file, &st) == 0 && S_ISREG(st.st_mode));
  close(file);

  // Waffle's private O_PATH oflag, as an undefined open flag bit would carry it.
  int forged = open("/w/f", O_RDONLY | FORGED_PATH_OFLAG);
  check("undefined flag bit is EINVAL", forged == -1 && errno == EINVAL);

  int search = open("/w/dir", O_SEARCH | O_DIRECTORY);
  check("open dir O_SEARCH", search >= 0);
  close(search);
  close(dir);

  puts(failures ? "FAIL open path stock" : "open path stock ok");
  return failures != 0;
}
