#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasi/api.h>
#ifdef WITH_RACE
#include <pthread.h>
#include <semaphore.h>
#endif

// The libc cwd string. It is the "/" literal until the first userspace chdir.
extern char *__wasilibc_cwd;
void __real_free(void *ptr);

static int failures;
static const char *initial_cwd;
static const char *expect_freed;
static int freed_count, freed_wrong, freed_initial;
static _Thread_local int in_chdir;

static void check(const char *what, int ok) {
  if (ok)
    return;
  printf("FAIL %s\n", what);
  failures++;
}

// Every buffer chdir frees is the cwd it replaced. The initial literal is counted and never
// handed to the allocator, so a regression reports here instead of corrupting the heap.
void __wrap_free(void *ptr) {
  if (ptr != NULL && ptr == initial_cwd) {
    __atomic_add_fetch(&freed_initial, 1, __ATOMIC_SEQ_CST);
    return;
  }
  if (ptr != NULL && in_chdir) {
    __atomic_add_fetch(&freed_count, 1, __ATOMIC_SEQ_CST);
    if (expect_freed == NULL || strcmp(ptr, expect_freed) != 0)
      __atomic_add_fetch(&freed_wrong, 1, __ATOMIC_SEQ_CST);
  }
  __real_free(ptr);
}

#ifdef WITH_HOOKS
// A Waffle filesystem that keeps a kernel cwd but answers chdir with ENOSYS, so chdir falls back
// to the userspace cwd. Without a "/" preopen chdir must not ask it at all.
static const char *kernel_cwd = "/";
static int chdir_hook_calls;
__wasi_errno_t __waffle_chdir_hook(const char *path) {
  (void)path;
  __atomic_add_fetch(&chdir_hook_calls, 1, __ATOMIC_SEQ_CST);
  return __WASI_ERRNO_NOSYS;
}
__wasi_errno_t __waffle_getcwd_hook(char *buf, uint32_t capacity, uint32_t *used) {
  uint32_t len = (uint32_t)strlen(kernel_cwd);
  *used = len;
  if (capacity < len)
    return __WASI_ERRNO_RANGE;
  memcpy(buf, kernel_cwd, len);
  return 0;
}
#endif

static void expect_cwd(const char *what, const char *want) {
  char buf[64];
  const char *got = getcwd(buf, sizeof buf);
  if (got != NULL && strcmp(got, want) == 0)
    return;
  printf("FAIL %s: getcwd %s, want %s\n", what, got ? got : "(null)", want);
  failures++;
}

static int tracked_chdir(const char *path) {
  in_chdir = 1;
  int ret = chdir(path);
  in_chdir = 0;
  return ret;
}

// Two ordinary directory changes on one thread: the first replaces the literal and frees
// nothing, the second frees exactly the first buffer.
static void sequential(const char *first, const char *second) {
  expect_freed = NULL;
  check("first chdir", tracked_chdir(first) == 0);
  check("first chdir frees nothing", freed_count == 0);
  expect_cwd("after first chdir", first);
  expect_freed = first;
  check("second chdir", tracked_chdir(second) == 0);
  check("second chdir frees the first cwd once", freed_count == 1 && freed_wrong == 0);
  expect_cwd("after second chdir", second);
}

#ifdef WITH_RACE
extern volatile int __wasilibc_cwd_lock;
void __real___unlock(volatile int *lock);
static sem_t published, resume;
static _Thread_local int pause_after_publish;

// Thread A stops right after the unlock that published its cwd, before chdir decides whether
// to free the cwd it replaced. That is the window two first calls used to race in.
void __wrap___unlock(volatile int *lock) {
  __real___unlock(lock);
  if (!pause_after_publish || lock != &__wasilibc_cwd_lock || __wasilibc_cwd == initial_cwd)
    return;
  pause_after_publish = 0;
  sem_post(&published);
  sem_wait(&resume);
}

static void *first_changer(void *target) {
  pause_after_publish = 1;
  int ok = tracked_chdir(target) == 0;
  // A chdir that never published must not leave the main thread waiting.
  if (pause_after_publish)
    sem_post(&published);
  return (void *)(long)ok;
}

// Two initial directory changes, deterministically interleaved: thread A publishes and stops,
// the main thread makes a whole chdir, then A finishes. Exactly A's buffer is freed, once.
static void concurrent(const char *target) {
  pthread_t thread;
  void *ok = NULL;
  expect_freed = target;
  if (sem_init(&published, 0, 0) || sem_init(&resume, 0, 0)) {
    check("semaphores", 0);
    return;
  }
  if (pthread_create(&thread, NULL, first_changer, (void *)target) != 0) {
    check("pthread_create", 0);
    return;
  }
  sem_wait(&published);
  check("second chdir while the first is unfinished", tracked_chdir(target) == 0);
  sem_post(&resume);
  check("pthread_join", pthread_join(thread, &ok) == 0 && ok != NULL);
  check("the replaced buffer was freed once", freed_count == 1 && freed_wrong == 0);
  expect_cwd("after interleaved chdirs", target);
}
#endif

#ifdef WITH_HOOKS
static const char *start_cwd(int scoped) {
  kernel_cwd = scoped ? "/sandbox" : "/";
  return kernel_cwd;
}
// A scoped process never asks the filesystem; a rooted one asks first and falls back.
static void check_hook_calls(int scoped, int changes) {
  check("chdir hook calls", chdir_hook_calls == (scoped ? 0 : changes));
}
#else
static const char *start_cwd(int scoped) {
  (void)scoped;
  return "/";
}
static void check_hook_calls(int scoped, int changes) {
  (void)scoped;
  (void)changes;
}
#endif

// Returns how many directory changes the phase made, or -1 for an unknown phase.
static int run_phase(const char *phase, const char *first, const char *second) {
  if (strcmp(phase, "sequential") == 0) {
    sequential(first, second);
    return 2;
  }
#ifdef WITH_RACE
  if (strcmp(phase, "concurrent") == 0) {
    concurrent(first);
    return 2;
  }
#endif
  return -1;
}

int main(int argc, char **argv) {
  if (argc != 3) {
    puts("usage: chdir-ownership root|noroot sequential|concurrent");
    return 2;
  }
  int scoped = strcmp(argv[1], "noroot") == 0;
  const char *mount = scoped ? "/sandbox" : "";
  char first[32], second[32];
  snprintf(first, sizeof first, "%s/d", mount);
  snprintf(second, sizeof second, "%s/d/e", mount);
  initial_cwd = __wasilibc_cwd;
  expect_cwd("initial cwd", start_cwd(scoped));
  // The first path lookup also sets up the preopens, which frees its own scratch. Do it here,
  // before any chdir is tracked.
  struct stat st;
  check("the target directory exists", stat(second, &st) == 0 && S_ISDIR(st.st_mode));
  int changes = run_phase(argv[2], first, second);
  if (changes < 0) {
    printf("FAIL unsupported phase %s\n", argv[2]);
    return 2;
  }
  check("the literal initial cwd was never freed", freed_initial == 0);
  check_hook_calls(scoped, changes);
  printf("%s chdir-ownership %s %s\n", failures ? "FAIL" : "ok", argv[1], argv[2]);
  return failures != 0;
}
