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

static int scenario_is(const char *name) {
  return !strcmp(scenario, name);
}

static int scenario_starts_with(const char *prefix) {
  return !strncmp(scenario, prefix, strlen(prefix));
}

static void mark(const char *s) {
  size_t n = strlen(s);
  if (write(STDOUT_FILENO, s, n) != (ssize_t)n) _Exit(99);
}

#ifdef _WAFFLE_CONTINUATION_FORK
static int in_child, preparing, reservations;

int __real___pthread_rwlock_rdlock(pthread_rwlock_t *);
int __wrap___pthread_rwlock_rdlock(pthread_rwlock_t *lock) {
  if (in_child) _Exit(89);
  return __real___pthread_rwlock_rdlock(lock);
}

static void prepare(void) {
  if (!scenario_is("prepare-exit") || preparing) return;
  preparing = 1;
  mark("Q");
  pthread_exit(&value);
}

static void during_exit(void *arg) {
  mark("H");
  if (scenario_is("prepare-exit")) {
    // The abandoned prepare has no reservation and no completion pass.
    if (reservations || fork() != 42 || reservations != 1) _Exit(88);
    return;
  }
  if (scenario_is("cleanup-fork") || scenario_is("child-recursive")) {
    if (fork()) _Exit(87);
    mark("R");
  }
}

static _Noreturn void exit_with_cleanup(void *p) {
  pthread_cleanup_push(during_exit, p);
  if (scenario_is("prepare-exit")) {
    fork();
    _Exit(86);
  }
  pthread_exit(p);
  pthread_cleanup_pop(0);
}
#endif

static void destructor(void *p) {
  if (p != &value) _Exit(98);
  mark("T");
#ifdef _WAFFLE_CONTINUATION_FORK
  if (scenario_is("tsd-fork")) {
    if (fork()) _Exit(85);
    mark("R");
  }
#endif
}

static void on_exit_handler(void) { mark("A"); }
static void parent(void) { mark("P"); }
static void child(void) {
  mark("C");
#ifdef _WAFFLE_CONTINUATION_FORK
  in_child = 1;
  // The exit-in-progress bit was copied when a cleanup handler forked.
  if (scenario_is("child-recursive")) pthread_exit(NULL);
#endif
}

#ifdef _WAFFLE_CONTINUATION_FORK
#include <wasi/waffle_posix.h>

int32_t __wrap___waffle_runtime_fs_cwd_route(void) {
  return __WAFFLE_CWD_PREOPENS;
}

// A secondary thread's exit announcement; Wasmtime has no runtime_proc.
int32_t __wrap___waffle_rp_thread_exit(void) { return 0; }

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
  reservations++;
  return scenario_starts_with("refused") ? -EAGAIN : 0;
}
int32_t __wafflify_suspend(int32_t arena, int32_t len) { return 1; }
int32_t __waffle_rp_fork_resume(void) {
  if (scenario_starts_with("parent") || scenario_is("prepare-exit")) return 42;
  if (scenario_starts_with("error")) return -ENOMEM;
  return 0;
}
int32_t __waffle_rp_exec(const char *json, uint32_t len) {
  mark("E");
  return -ENOENT;
}
#endif

static void detach_self(void *arg) {
  // Publishing DT_EXITING before callbacks would make detach join itself.
  if (pthread_detach(pthread_self())) _Exit(83);
  mark("D");
}

static void *routine(void *arg) {
  if (caller || pthread_setspecific(key, arg)) _Exit(97);
  caller = 1;
  if (scenario_is("detach-cleanup")) {
    pthread_cleanup_push(detach_self, NULL);
    pthread_exit(arg);
    pthread_cleanup_pop(0);
  }
  if (scenario_is("detached-exit") || scenario_is("detach-after")) pthread_exit(arg);
#ifdef _WAFFLE_CONTINUATION_FORK
  if (scenario_is("ordinary") || scenario_is("detached")) return arg;
  if (scenario_is("cleanup-fork") || scenario_is("child-recursive") ||
      scenario_is("tsd-fork") || scenario_is("prepare-exit"))
    exit_with_cleanup(arg);
  pid_t pid = fork();
  if (pid < 0) {
    int expected = scenario_starts_with("refused") ? EAGAIN : ENOMEM;
    if (errno != expected) _Exit(96);
  }
  if (pid > 0 && pid != 42) _Exit(84);
  if (!pid && scenario_is("explicit")) _Exit(37);
  if (scenario_starts_with("exec")) {
    char *argv[] = {"/missing", NULL};
    char *env[] = {NULL};
    if (execve(argv[0], argv, env) != -1 || errno != ENOENT) _Exit(95);
  }
  if (!pid) mark("R");
  if (strstr(scenario, "-exit")) exit_with_cleanup(arg);
#endif
  return arg;
}

int main(int argc, char **argv) {
  if (argc != 2) return 1;
  scenario = argv[1];
  if (pthread_atfork(NULL, parent, child) || pthread_key_create(&key, destructor)) return 2;
  if (atexit(on_exit_handler) || fputs("B", stdout) == EOF) return 3;
#ifdef _WAFFLE_CONTINUATION_FORK
  if (pthread_atfork(prepare, NULL, NULL)) return 8;
  if (scenario_is("main-exit")) {
    if (pthread_setspecific(key, &value) || fork()) return 9;
    exit_with_cleanup(&value);
  }
#endif
  caller = 2;
  pthread_t thread;
  if (scenario_starts_with("detached")) {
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
  if (scenario_is("detach-cleanup")) return 0;
  if (scenario_is("detach-after")) {
    if (pthread_detach(thread)) return 10;
    mark("D");
    return 0;
  }
  void *result = NULL;
  if (pthread_join(thread, &result) || result != &value || caller != 2) return 5;
  mark("J");
  return 0;
}
