// Script spawn admission and the continuation results, then call the actual
// thread entry, cleanup and join paths on the pthread stack.
// A child result is local to this process, with no live Waffle fork or copied memory.
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { THREAD_ID = 2 };
static void *pending;
extern void enter_thread(int id, void *args);

int32_t __wrap___wasi_thread_spawn(void *arg) {
  pending = arg;
  return THREAD_ID;
}

int32_t __waffle_runtime_signal(int32_t sig, int32_t mode) { return 0; }

static pthread_key_t key;
static int value;
static _Thread_local int caller;
static const char *scenario;

static void mark(const char *s) {
  size_t n = strlen(s);
  if (write(STDOUT_FILENO, s, n) != (ssize_t)n) _Exit(99);
}

static void destructor(void *p) {
  if (p != &value) _Exit(98);
  mark("T");
}

static void on_exit_handler(void) { mark("A"); }
static void parent(void) { mark("P"); }
static void child(void) { mark("C"); }

#ifdef _WAFFLE_CONTINUATION_FORK
#include <wasi/waffle_posix.h>

int32_t __wrap___waffle_runtime_fs_cwd_route(void) {
  return __WAFFLE_CWD_PREOPENS;
}

uint32_t __wrap___waffle_runtime_fs_getcwd(char *buf, uint32_t capacity,
                                           uint32_t *used) {
  static const char cwd[] = "/work";
  *used = sizeof cwd - 1;
  if (capacity < *used) return ERANGE;
  memcpy(buf, cwd, *used);
  return 0;
}

int32_t __waffle_rp_signal(int32_t sig, int32_t mode) { return 0; }
int32_t __waffle_rp_fork_reserve(void) {
  return !strcmp(scenario, "refused") ? -EAGAIN : 0;
}
int32_t __wafflify_suspend(int32_t arena, int32_t len) { return 1; }
int32_t __waffle_rp_fork_resume(void) {
  if (!strcmp(scenario, "parent")) return 42;
  if (!strcmp(scenario, "error")) return -ENOMEM;
  return 0;
}
int32_t __waffle_rp_exec(const char *json, uint32_t len) {
  mark("E");
  return -ENOENT;
}
#endif

static void *routine(void *arg) {
  if (caller || pthread_setspecific(key, arg)) _Exit(97);
  caller = 1;
#ifdef _WAFFLE_CONTINUATION_FORK
  if (!strcmp(scenario, "ordinary") || !strcmp(scenario, "detached")) return arg;
  pid_t pid = fork();
  if (pid < 0) {
    int expected = !strcmp(scenario, "refused") ? EAGAIN : ENOMEM;
    if (errno != expected) _Exit(96);
    return arg;
  }
  if (pid) return pid == 42 ? arg : NULL;
  if (!strcmp(scenario, "explicit")) _Exit(37);
  if (!strcmp(scenario, "exec")) {
    char *argv[] = {"/missing", NULL};
    char *env[] = {NULL};
    if (execve(argv[0], argv, env) != -1 || errno != ENOENT) _Exit(95);
  }
  mark("R");
#endif
  return arg;
}

int main(int argc, char **argv) {
  if (argc != 2) return 1;
  scenario = argv[1];
  if (pthread_atfork(NULL, parent, child) || pthread_key_create(&key, destructor)) return 2;
  if (atexit(on_exit_handler) || fputs("B", stdout) == EOF) return 3;
  caller = 2;
  pthread_t thread;
  if (!strcmp(scenario, "detached")) {
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) || pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED))
      return 6;
    if (pthread_create(&thread, &attr, routine, &value)) return 7;
    enter_thread(THREAD_ID, pending);
    pthread_attr_destroy(&attr);
    // The next creation must be able to take the list and free the previous stack.
    mark("D");
  }
  if (pthread_create(&thread, NULL, routine, &value)) return 4;
  enter_thread(THREAD_ID, pending);
  void *result = NULL;
  if (pthread_join(thread, &result) || result != &value || caller != 2) return 5;
  mark("J");
  return 0;
}
