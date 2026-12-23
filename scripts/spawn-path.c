// The record that posix_spawn and posix_spawnp hand to the kernel. Wasmtime
// has no processes, so the stand-in kernel compares each field with what the
// call was given, refuses, and the caller gets that error back.
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wasi/waffle_start.h>

#include "../libc-top-half/musl/src/process/fdop.h"

enum { TARGET_FD = 7, SOURCE_FD = 5, CLOSED_FD = 9, OPEN_MODE = 0640 };

static struct {
  const char *path;
  const char *search_path;
  char *const *argv;
  char *const *envp;
  const struct fdop *actions;
  uint64_t mask, defaults;
  int has_mask, has_defaults;
  uint32_t flags;
  pid_t process_group;
} want;
static int calls;

static int same(const char *a, const char *b) {
  return a == b || (a && b && strcmp(a, b) == 0);
}

int32_t __wrap___waffle_rp_spawn(const struct waffle_spawn *request, uint32_t size) {
  assert(size == sizeof *request);
  assert(same(request->exec.path, want.path));
  assert(same(request->search_path, want.search_path));
  // The caller's own lists: nothing is copied or encoded.
  assert(request->exec.argv == want.argv && request->exec.envp == want.envp);
  assert(request->actions == want.actions);
  assert(!request->signal_mask == !want.has_mask);
  assert(!request->signal_default == !want.has_defaults);
  assert(!want.has_mask || *request->signal_mask == want.mask);
  assert(!want.has_defaults || *request->signal_default == want.defaults);
  assert(request->flags == want.flags);
  assert(request->process_group == want.process_group);
  calls++;
  return -ENOENT;
}

static uint64_t bit(int sig) { return UINT64_C(1) << (sig - 1); }

static void refused(int error, pid_t pid) {
  assert(error == ENOENT && errno == ERANGE && pid == -1);
}

static void paths(char *const argv[], char *const envp[]) {
  pid_t pid = -1;
  want.path = "tool";
  want.search_path = "/parent";
  refused(posix_spawnp(&pid, "tool", NULL, NULL, argv, envp), pid);
  const char *lists[] = {":/other", "", NULL};
  for (size_t i = 0; i < sizeof lists / sizeof lists[0]; ++i) {
    want.search_path = lists[i] ? lists[i] : "/bin:/usr/bin";
    refused(__waffle_spawnp_with_path(&pid, "tool", NULL, NULL, argv, envp, lists[i]), pid);
  }
  want.search_path = NULL;
  refused(posix_spawn(&pid, "tool", NULL, NULL, argv, envp), pid);
  want.path = "./tool";
  refused(__waffle_spawnp_with_path(&pid, "./tool", NULL, NULL, argv, envp, "/ignored"), pid);
  assert(strcmp(getenv("PATH"), "/parent") == 0);
  assert(unsetenv("PATH") == 0);
  want.path = "tool";
  want.search_path = "/bin:/usr/bin";
  refused(posix_spawnp(&pid, "tool", NULL, NULL, argv, envp), pid);
  want.search_path = NULL;
  int before = calls;
  refused(posix_spawn(&pid, "", NULL, NULL, argv, envp), pid);
  assert(calls == before);
}

// The kernel walks the actions from the newest to the oldest.
static void file_actions(char *const argv[], char *const envp[]) {
  posix_spawn_file_actions_t actions;
  assert(posix_spawn_file_actions_init(&actions) == 0);
  assert(posix_spawn_file_actions_addchdir_np(&actions, "child") == 0);
  assert(posix_spawn_file_actions_addopen(&actions, TARGET_FD, "out", O_WRONLY | O_CREAT,
                                          OPEN_MODE) == 0);
  assert(posix_spawn_file_actions_adddup2(&actions, SOURCE_FD, TARGET_FD) == 0);
  assert(posix_spawn_file_actions_addclose(&actions, CLOSED_FD) == 0);
  want.actions = actions.__actions;
  const struct fdop *action = want.actions;
  assert(action->cmd == FDOP_CLOSE && action->fd == CLOSED_FD);
  action = action->next;
  assert(action->cmd == FDOP_DUP2 && action->srcfd == SOURCE_FD && action->fd == TARGET_FD);
  action = action->next;
  assert(action->cmd == FDOP_OPEN && action->fd == TARGET_FD && action->mode == OPEN_MODE);
  assert(action->oflag == (O_WRONLY | O_CREAT) && !strcmp(action->path, "out"));
  action = action->next;
  assert(action->cmd == FDOP_CHDIR && !strcmp(action->path, "child") && !action->next);
  pid_t pid = -1;
  refused(posix_spawn(&pid, "tool", &actions, NULL, argv, envp), pid);
  want.actions = NULL;
  assert(posix_spawn_file_actions_destroy(&actions) == 0);
}

static void signals(char *const argv[], char *const envp[]) {
  posix_spawnattr_t attr;
  sigset_t set;
  pid_t pid = -1;
  assert(posix_spawnattr_init(&attr) == 0);
  assert(sigemptyset(&set) == 0 && sigaddset(&set, SIGUSR1) == 0);
  assert(posix_spawnattr_setsigmask(&attr, &set) == 0);
  assert(sigemptyset(&set) == 0 && sigaddset(&set, SIGPIPE) == 0);
  assert(posix_spawnattr_setsigdefault(&attr, &set) == 0);
  // Without its flag, a set says nothing.
  refused(posix_spawn(&pid, "tool", NULL, &attr, argv, envp), pid);
  want.has_mask = 1;
  want.mask = bit(SIGUSR1);
  assert(posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK) == 0);
  refused(posix_spawn(&pid, "tool", NULL, &attr, argv, envp), pid);
  want.has_defaults = 1;
  want.defaults = bit(SIGPIPE);
  assert(posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF) == 0);
  refused(posix_spawn(&pid, "tool", NULL, &attr, argv, envp), pid);
  assert(posix_spawnattr_destroy(&attr) == 0);
}

// The kernel makes the session and joins the group, and says what Linux says.
static void places(char *const argv[], char *const envp[]) {
  static const short all[] = {POSIX_SPAWN_SETPGROUP, POSIX_SPAWN_SETSID, POSIX_SPAWN_RESETIDS,
                              POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSID};
  static const pid_t groups[] = {0, 1234, -1};
  posix_spawnattr_t attr;
  pid_t pid = -1;
  assert(posix_spawnattr_init(&attr) == 0);
  // This one is a hint, and there is nothing to do for it.
  assert(posix_spawnattr_setflags(&attr, POSIX_SPAWN_USEVFORK) == 0);
  refused(posix_spawn(&pid, "tool", NULL, &attr, argv, envp), pid);
  for (size_t i = 0; i < sizeof all / sizeof all[0]; ++i) {
    for (size_t j = 0; j < sizeof groups / sizeof groups[0]; ++j) {
      want.flags = all[i];
      want.process_group = groups[j];
      assert(posix_spawnattr_setflags(&attr, all[i]) == 0);
      assert(posix_spawnattr_setpgroup(&attr, groups[j]) == 0);
      refused(posix_spawn(&pid, "tool", NULL, &attr, argv, envp), pid);
    }
  }
  assert(posix_spawnattr_destroy(&attr) == 0);
}

int main(void) {
  assert(setenv("PATH", "/parent", 1) == 0);
  // The child's environment and the search path are independent.
  char *argv[] = {"tool", NULL};
  char *envp[] = {"PATH=:/other", NULL};
  want.argv = argv;
  want.envp = envp;
  errno = ERANGE;
  paths(argv, envp);
  file_actions(argv, envp);
  signals(argv, envp);
  want.has_mask = want.has_defaults = 0;
  places(argv, envp);
  puts("spawn path ok");
  return 0;
}
