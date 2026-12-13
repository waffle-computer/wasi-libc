// Capture the request at the existing kernel boundary. Wasmtime provides no
// process service, so stop before allocating a child and check the error path.
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wasi/waffle_posix.h>

int32_t __wrap___waffle_runtime_fs_cwd_route(void) {
  return __WAFFLE_CWD_PREOPENS;
}

// Serve the filesystem cwd both for the size probe and for the actual copy.
uint32_t __wrap___waffle_runtime_fs_getcwd(char *buf, uint32_t capacity,
                                          uint32_t *used) {
  static const char cwd[] = "/work";
  *used = sizeof cwd - 1;
  if (capacity < *used)
    return ERANGE;
  memcpy(buf, cwd, *used);
  return 0;
}

int32_t __wrap___waffle_rp_job_of(int32_t pid) {
  assert(pid == 0);
  return 0;
}

int32_t __wrap___waffle_rp_spawn(const char *json, uint32_t len) {
  assert(fwrite(json, 1, len, stdout) == len);
  putchar('\n');
  return -ENOENT;
}

int main(void) {
  posix_spawn_file_actions_t actions;
  assert(posix_spawn_file_actions_init(&actions) == 0);
  assert(posix_spawn_file_actions_addchdir_np(&actions, "child") == 0);
  assert(setenv("PATH", "/parent", 1) == 0);
  char *argv[] = {"tool", NULL};
  char *envp[] = {"PATH=:/other", NULL};
  pid_t pid = -1;
  errno = ERANGE;
  assert(posix_spawnp(&pid, "tool", &actions, NULL, argv, envp) == ENOENT);
  assert(errno == ERANGE && pid == -1);
  const char *paths[] = {":/other", "", NULL};
  for (size_t i = 0; i < sizeof paths / sizeof paths[0]; ++i) {
    assert(__waffle_spawnp_with_path(&pid, "tool", &actions, NULL, argv, envp,
                                     paths[i]) == ENOENT);
    assert(errno == ERANGE && pid == -1);
  }
  assert(__waffle_spawnp_with_path(&pid, "./tool", &actions, NULL, argv, envp,
                                   "/ignored") == ENOENT);
  assert(posix_spawn(&pid, "tool", &actions, NULL, argv, envp) == ENOENT);
  assert(errno == ERANGE && pid == -1);
  assert(strcmp(getenv("PATH"), "/parent") == 0);
  assert(unsetenv("PATH") == 0);
  assert(posix_spawnp(&pid, "tool", &actions, NULL, argv, envp) == ENOENT);
  assert(posix_spawn_file_actions_destroy(&actions) == 0);
  return 0;
}
