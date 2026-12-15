#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasi/api.h>
#include <wasi/libc.h>
#include <wasi/libc-find-relpath.h>
#ifdef WITH_RACE
#include <pthread.h>
#include <semaphore.h>
#endif

// The libc cwd string. It is the "/" literal until the first userspace chdir.
extern char *__wasilibc_cwd;
void __real_free(void *ptr);

static int failures;
static const char *initial_cwd;
static char *expect_freed;
static int freed_count, freed_initial;
static _Thread_local int in_chdir;

static void check(const char *what, int ok) {
  if (ok)
    return;
  printf("FAIL %s\n", what);
  failures++;
}

// Hold both prefix allocations until the test checks their lifetimes. The
// table entry is poisoned immediately on reset, before chdir can publish.
static const char *table_prefix;
static char *owned_prefix;
static int table_frees, owned_frees;
static int reset_pending, track_prefix;

enum fault { OK, PREFIX, RELATIVE, PUBLISH, OVERFLOW, PREFIX_OVERFLOW };
static enum fault fault;
static char *tracked_relative;
static int relative_frees;
static int injected;

char *__real_strdup(const char *);
char *__wrap_strdup(const char *name) {
  if (fault != PREFIX)
    return __real_strdup(name);
  injected++;
  errno = ENOMEM;
  return NULL;
}

size_t __real_strlen(const char *);
size_t __wrap_strlen(const char *name) {
  if (fault >= OVERFLOW && name == owned_prefix) {
    injected++;
    return fault == OVERFLOW ? SIZE_MAX - 3 : SIZE_MAX - 1;
  }
  return __real_strlen(name);
}

void *__real_realloc(void *, size_t);
void *__wrap_realloc(void *ptr, size_t len) {
  if ((fault == RELATIVE && !ptr) || (fault == PUBLISH && ptr)) {
    injected++;
    errno = ENOMEM;
    return NULL;
  }
  // An overflow must fail before reaching the publishing realloc.
  assert(fault < OVERFLOW || !ptr);
  void *next = __real_realloc(ptr, len);
  if (fault != OK)
    tracked_relative = next;
  return next;
}

void __wrap_free(void *ptr) {
  if (!ptr)
    return;
  if (ptr == tracked_relative) {
    relative_frees++;
    return;
  }
  if (ptr == initial_cwd) {
    __atomic_add_fetch(&freed_initial, 1, __ATOMIC_SEQ_CST);
    return;
  }
  if (ptr == table_prefix) {
    table_frees++;
    memset(ptr, '!', strlen(ptr));
    return;
  }
  if (ptr == owned_prefix) {
    owned_frees++;
    return;
  }
  if (in_chdir && ptr == expect_freed) {
    memset(ptr, '!', strlen(ptr));
    __atomic_add_fetch(&freed_count, 1, __ATOMIC_SEQ_CST);
    return;
  }
  __real_free(ptr);
}

int __real___wasilibc_find_abspath_owned(const char *, char **, const char **);
int __wrap___wasilibc_find_abspath_owned(const char *path, char **prefix,
                                         const char **relative) {
  int fd = __real___wasilibc_find_abspath_owned(path, prefix, relative);
  if ((reset_pending || track_prefix || fault != OK) && fd >= 0)
    owned_prefix = *prefix;
  return fd;
}

#ifdef WITH_HOOKS
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#include <wasi/waffle_posix.h>
int32_t __waffle_cwd_route_hook(void) { return __WAFFLE_CWD_PREOPENS; }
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

static void allocation_failures(const char *path, const char *want) {
  for (fault = PREFIX; fault <= PREFIX_OVERFLOW; ++fault) {
    injected = relative_frees = owned_frees = 0;
    assert(chdir(path) < 0 && errno == ENOMEM && injected == 1);
    assert(owned_frees == (fault != PREFIX));
    assert(relative_frees == (fault >= PUBLISH));
    __real_free(owned_prefix);
    __real_free(tracked_relative);
    owned_prefix = tracked_relative = NULL;
    expect_cwd("failed allocation preserves cwd", want);
  }
  fault = OK;
}

static void check_replacement(void) {
  check("the replaced buffer was freed once", freed_count == 1);
  if (freed_count && expect_freed != initial_cwd)
    __real_free(expect_freed);
  expect_freed = NULL;
}

// Only the second change replaces an allocated cwd.
static void sequential(const char *first, const char *second) {
  expect_freed = NULL;
  check("first chdir", tracked_chdir(first) == 0);
  check("first chdir replaces only the literal", freed_count == 0);
  expect_cwd("after first chdir", first);
  expect_freed = __wasilibc_cwd;
  check("second chdir", tracked_chdir(second) == 0);
  check_replacement();
  expect_cwd("after second chdir", second);
}

#ifdef WITH_RACE
extern volatile int __wasilibc_cwd_lock;
void __real___unlock(volatile int *lock);
static sem_t paused, resume;
enum pause_point { NONE, AFTER_LOOKUP, AFTER_PUBLISH };
static _Thread_local enum pause_point stop_at;

static void pause_changer(void) {
  stop_at = NONE;
  sem_post(&paused);
  sem_wait(&resume);
}

#endif

int __real_fstatat(int, const char *, struct stat *, int);
int __wrap_fstatat(int fd, const char *path, struct stat *st, int flags) {
  if (reset_pending) {
    reset_pending = 0;
    check("private prefix before reset", owned_prefix && owned_prefix != table_prefix);
    __wasilibc_reset_preopens();
    check("reset frees only the table prefix", table_frees == 1 && !owned_frees);
  }
  int result = __real_fstatat(fd, path, st, flags);
#ifdef WITH_RACE
  if (stop_at == AFTER_LOOKUP)
    pause_changer();
#endif
  return result;
}

static void reset_during_change(const char *path, int error, const char *want) {
  const char *relative;
  check("lookup before reset", __wasilibc_find_abspath(path, &table_prefix, &relative) >= 0);
  table_frees = owned_frees = 0;
  reset_pending = 1;
  int result = chdir(path);
  int saved = errno;
  check("change across reset", error ? result == -1 && saved == error : result == 0);
  check("both prefix allocations freed once", !reset_pending && table_frees == 1 && owned_frees == 1);
  if (owned_frees && owned_prefix != table_prefix)
    __real_free(owned_prefix);
  if (table_frees)
    __real_free((void *)table_prefix);
  table_prefix = owned_prefix = NULL;
  expect_cwd("cwd after reset", want);
}

#ifdef WITH_RACE
// Thread A stops right after the unlock that published its cwd, before chdir decides whether
// to free the cwd it replaced. That is the window two first calls used to race in.
void __wrap___unlock(volatile int *lock) {
  int published = stop_at == AFTER_PUBLISH && lock == &__wasilibc_cwd_lock &&
                  __wasilibc_cwd != initial_cwd;
  __real___unlock(lock);
  if (published)
    pause_changer();
}

struct change {
  const char *target;
  enum pause_point point;
};

static void *first_changer(void *arg) {
  const struct change *change = arg;
  stop_at = change->point;
  int ok = tracked_chdir(change->target) == 0;
  // A failed chdir must not leave the main thread waiting.
  if (stop_at != NONE) {
    sem_post(&paused);
    return NULL;
  }
  return (void *)(long)ok;
}

// The worker has validated its directory but has not published it yet.
// Close the mount and poison the table prefix on reset.
// Readers can see either complete cwd while the worker resumes.
static void reset_race(const char *first, const char *second) {
  enum { ROOT = 3, ROUNDS = 32 };
  assert(!sem_init(&paused, 0, 0));
  assert(!sem_init(&resume, 0, 0));
  for (int i = 0; i < ROUNDS; ++i) {
    assert(chdir(first) == 0);
    int fd = openat(ROOT, ".", O_RDONLY | O_DIRECTORY);
    assert(fd > ROOT && !__wasilibc_register_preopened_fd(fd, "/alias"));
    struct change change = {"/alias/d/e", AFTER_LOOKUP};
    const char *relative;
    assert(__wasilibc_find_abspath(change.target, &table_prefix, &relative) == fd);
    expect_freed = __wasilibc_cwd;
    table_frees = owned_frees = freed_count = 0;
    track_prefix = 1;
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, first_changer, &change));
    assert(!sem_wait(&paused));
    assert(owned_prefix && owned_prefix != table_prefix);
    assert(close(fd) == 0 && !table_frees);
    __wasilibc_reset_preopens();
    assert(table_frees == 1 && !owned_frees);
    expect_cwd("before publication", first);
    assert(!sem_post(&resume));
    char buf[64];
    assert(getcwd(buf, sizeof buf) == buf);
    assert(!strcmp(buf, first) || !strcmp(buf, change.target));
    void *ok;
    assert(!pthread_join(thread, &ok) && ok);
    track_prefix = 0;
    assert(owned_frees == 1 && table_frees == 1);
    __real_free(owned_prefix);
    __real_free((void *)table_prefix);
    table_prefix = owned_prefix = NULL;
    check_replacement();
    expect_cwd("after publication", change.target);
    expect_freed = __wasilibc_cwd;
    freed_count = 0;
    assert(!tracked_chdir(second));
    check_replacement();
  }
  assert(!sem_destroy(&paused));
  assert(!sem_destroy(&resume));
}

// The main thread finishes while the other call is paused. The last call to
// publish determines the cwd and frees the buffer published first.
static void concurrent(const char *target, const char *other, enum pause_point point) {
  struct change change = {target, point};
  pthread_t thread;
  void *ok = NULL;

  if (sem_init(&paused, 0, 0) || sem_init(&resume, 0, 0)) {
    check("semaphores", 0);
    return;
  }
  if (pthread_create(&thread, NULL, first_changer, &change) != 0) {
    check("pthread_create", 0);
    return;
  }
  sem_wait(&paused);
  if (point == AFTER_PUBLISH)
    expect_freed = __wasilibc_cwd;
  check("second chdir while the first is unfinished", tracked_chdir(other) == 0);
  if (point == AFTER_LOOKUP)
    expect_freed = __wasilibc_cwd;
  sem_post(&resume);
  check("pthread_join", pthread_join(thread, &ok) == 0 && ok != NULL);
  check_replacement();
  expect_cwd("after interleaved chdirs", point == AFTER_PUBLISH ? other : target);
}
#endif

#ifdef WITH_HOOKS
static const char *start_cwd(int scoped) {
  kernel_cwd = scoped ? "/sandbox" : "/";
  return kernel_cwd;
}
#else
static const char *start_cwd(int scoped) {
  (void)scoped;
  return "/";
}
#endif

static int run_phase(const char *phase, const char *first, const char *second) {
  if (strcmp(phase, "sequential") == 0) {
    sequential(first, second);
    return 0;
  }
#ifdef WITH_RACE
  if (strcmp(phase, "reset") == 0) {
    reset_race(first, second);
    return 0;
  }
  if (strcmp(phase, "concurrent") == 0) {
    concurrent(first, first, AFTER_PUBLISH);
    return 0;
  }
  if (strcmp(phase, "lookup") == 0) {
    // The shorter second lookup fits the first path's capacity.
    concurrent(second, first, AFTER_LOOKUP);
    return 0;
  }
#endif
  return -1;
}

int main(int argc, char **argv) {
  if (argc != 3) {
    puts("usage: chdir-ownership root|noroot sequential|concurrent|lookup|reset");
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
  if (run_phase(argv[2], first, second) < 0) {
    printf("FAIL unsupported phase %s\n", argv[2]);
    return 2;
  }
  if (strcmp(argv[2], "sequential") == 0) {
    const char *root = scoped ? "/sandbox" : "/";
    check("preopen root", chdir(root) == 0);
    expect_cwd("root has no dot suffix", root);
    check("missing directory", chdir("missing") == -1 && errno == ENOENT);
    check("plain file", chdir("file") == -1 && errno == ENOTDIR);
    expect_cwd("failed changes preserve cwd", root);
    allocation_failures(first, root);
    reset_during_change(first, 0, first);
    reset_during_change(scoped ? "/sandbox/missing" : "/missing", ENOENT, first);
    reset_during_change(scoped ? "/sandbox/file" : "/file", ENOTDIR, first);
  }
  check("the literal initial cwd was never freed", freed_initial == 0);
#ifdef WITH_HOOKS
  check("local changes never call the host", chdir_hook_calls == 0);
#endif
  printf("%s chdir-ownership %s %s\n", failures ? "FAIL" : "ok", argv[1], argv[2]);
  return failures != 0;
}
