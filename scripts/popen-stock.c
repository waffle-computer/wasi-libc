// Without waffle-process.o there is no posix_spawn or __waitpid_nocancel: popen fails with ENOSYS
// before it creates a pipe or a stream, and pclose fails with ENOSYS and leaves the stream open.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define WORK_DIR "/work"
#define WORK_FILE WORK_DIR "/stream"

static int failures;

static void check(const char *what, int ok) {
  if (ok)
    return;
  printf("FAIL %s (errno %d)\n", what, errno);
  failures++;
}

static int next_fd(void) {
  int fd = open(WORK_DIR, O_RDONLY | O_DIRECTORY);
  if (fd >= 0)
    close(fd);
  return fd;
}

int main(void) {
  static const char text[] = "still open\n";
  char back[sizeof text] = "";
  int before = next_fd();
  const char *modes[] = {"r", "w", "re", "x"};
  for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++) {
    errno = 0;
    check("popen fails with ENOSYS", popen("echo hello", modes[i]) == NULL && errno == ENOSYS);
  }
  check("popen opened no descriptor", next_fd() == before);

  FILE *f = fopen(WORK_FILE, "w+");
  check("fopen", f != NULL);
  if (!f)
    return 1;
  errno = 0;
  check("pclose fails with ENOSYS", pclose(f) == -1 && errno == ENOSYS);
  check("the stream stays open", fputs(text, f) >= 0 && fflush(f) == 0);
  rewind(f);
  check("the stream reads back", fgets(back, sizeof back, f) && !strcmp(back, text));
  check("fclose", fclose(f) == 0);
  check("unlink", unlink(WORK_FILE) == 0);
  if (failures)
    return 1;
  puts("popen stock ok");
  return 0;
}
