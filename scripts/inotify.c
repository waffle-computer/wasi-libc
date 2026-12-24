// What the inotify calls hand to the kernel and what they report, with a kernel
// that answers what the test wants. With KERNEL_CWD the program links
// waffle-process.o, and the kernel knows the working directory. Without it libc
// keeps the directory, so the kernel has to get the whole path.
#define _GNU_SOURCE
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);          \
      _Exit(1);                                                                \
    }                                                                          \
  } while (0)

enum { WATCHER = 9, WATCH = 4, WIRE_CLOEXEC = 1, WIRE_NONBLOCK = 2 };

static int calls, answer, asked_fd, asked_flags, asked_watch;
static uint32_t asked_mask;
static char asked_path[64];

int32_t __wrap___waffle_rf_inotify_init1(int32_t flags) {
  calls++;
  asked_flags = flags;
  return answer;
}

int32_t __wrap___waffle_rf_inotify_add_watch(int32_t fd, const char *path, size_t length,
                                             uint32_t mask) {
  calls++;
  asked_fd = fd;
  asked_mask = mask;
  CHECK(length < sizeof asked_path);
  memcpy(asked_path, path, length);
  asked_path[length] = '\0';
  return answer;
}

int32_t __wrap___waffle_rf_inotify_rm_watch(int32_t fd, int32_t watch) {
  calls++;
  asked_fd = fd;
  asked_watch = watch;
  return answer;
}

static int refused(int result, int error) { return result == -1 && errno == error; }

static int asks_for(const char *path, const char *wanted) {
  return inotify_add_watch(WATCHER, path, IN_CREATE) == WATCH && !strcmp(asked_path, wanted);
}

int main(void) {
  answer = WATCHER;
  CHECK(inotify_init() == WATCHER && asked_flags == 0);
  CHECK(inotify_init1(0) == WATCHER && asked_flags == 0);
  CHECK(inotify_init1(IN_CLOEXEC) == WATCHER && asked_flags == WIRE_CLOEXEC);
  CHECK(inotify_init1(IN_NONBLOCK) == WATCHER && asked_flags == WIRE_NONBLOCK);
  CHECK(inotify_init1(IN_CLOEXEC | IN_NONBLOCK) == WATCHER);
  CHECK(asked_flags == (WIRE_CLOEXEC | WIRE_NONBLOCK));

  answer = WATCH;
  uint32_t mask = IN_ALL_EVENTS | IN_ONLYDIR | IN_ONESHOT;
  CHECK(inotify_add_watch(WATCHER, "/some/folder", mask) == WATCH);
  CHECK(asked_fd == WATCHER && asked_mask == mask && !strcmp(asked_path, "/some/folder"));
  CHECK(asks_for("", ""));
#ifdef KERNEL_CWD
  CHECK(asks_for("in", "in"));
  CHECK(asks_for("./in/../in", "./in/../in"));
#else
  CHECK(asks_for("in", "/in"));
  CHECK(mkdir("/sub", 0755) == 0 && chdir("/sub") == 0);
  CHECK(asks_for("in", "/sub/in"));
  CHECK(asks_for("/in", "/in"));
#endif

  answer = 0;
  CHECK(inotify_rm_watch(WATCHER, WATCH) == 0);
  CHECK(asked_fd == WATCHER && asked_watch == WATCH);

  // What the kernel refuses comes back in errno.
  answer = -EMFILE;
  CHECK(refused(inotify_init1(0), EMFILE));
  answer = -ENOSPC;
  CHECK(refused(inotify_add_watch(WATCHER, "/in", IN_CREATE), ENOSPC));
  answer = -EINVAL;
  CHECK(refused(inotify_rm_watch(WATCHER, WATCH), EINVAL));

  // These never reach the kernel.
  calls = 0;
  CHECK(refused(inotify_init1(1), EINVAL));
  CHECK(refused(inotify_add_watch(WATCHER, NULL, IN_CREATE), EFAULT));
  CHECK(calls == 0);

  puts("inotify ok");
  return 0;
}
