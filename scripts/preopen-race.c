// Stop in each host mutation until a sibling tries to take the table lock.
// Reset would rediscover the old mount if it ran before close completed.
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <string.h>
#include <unistd.h>
#include <wasi/api.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/libc.h>

enum { MOUNT = 3, DECOY, TARGET, ROUNDS = 32 };
enum operation { COLD_DUP, CLOSE, DUP, RENUMBER };
static enum operation operation;
static sem_t enter, attempted, done;
static _Thread_local int observing, held;
static int mounted;
extern volatile int __waffle_preopens_lock;

void __real___lock(volatile int *);
void __real___unlock(volatile int *);
void __wrap___lock(volatile int *lock) {
  if (observing && lock == &__waffle_preopens_lock) {
    observing = 0;
    assert(!sem_post(&attempted));
  }
  __real___lock(lock);
  if (lock == &__waffle_preopens_lock)
    held = 1;
}

void __wrap___unlock(volatile int *lock) {
  if (lock == &__waffle_preopens_lock)
    held = 0;
  __real___unlock(lock);
}

int __wrap___waffle_runtime_signal(int signal, int mode) { __builtin_trap(); }

__wasi_errno_t __wrap___wasi_fd_prestat_get(__wasi_fd_t fd,
                                            __wasi_prestat_t *out) {
  assert(held && operation != COLD_DUP);
  if (fd != MOUNT || !mounted)
    return __WASI_ERRNO_BADF;
  out->tag = __WASI_PREOPENTYPE_DIR;
  out->u.dir.pr_name_len = strlen("/a");
  return 0;
}

__wasi_errno_t __wrap___wasi_fd_prestat_dir_name(__wasi_fd_t fd, uint8_t *name,
                                                 __wasi_size_t len) {
  assert(held && mounted && fd == MOUNT && len == strlen("/a"));
  memcpy(name, "/a", len);
  return 0;
}

__wasi_errno_t __wrap___wasi_fd_fdstat_get(__wasi_fd_t fd,
                                           __wasi_fdstat_t *out) {
  assert(held);
  return __WASI_ERRNO_BADF;
}

static void replace(enum operation expected) {
  assert(held && mounted && operation == expected);
  assert(!sem_post(&enter));
  assert(!sem_wait(&attempted));
  mounted = 0;
}

__wasi_errno_t __wrap___wasi_fd_close(__wasi_fd_t fd) {
  assert(fd == MOUNT);
  replace(CLOSE);
  return 0;
}

__wasi_errno_t __wrap___wasi_fd_renumber(__wasi_fd_t fd, __wasi_fd_t target) {
  assert(fd == MOUNT && target == TARGET);
  replace(RENUMBER);
  return 0;
}

int32_t __wrap___waffle_rp_fd_cloexec(uint32_t fd, int32_t mode) {
  __builtin_trap();
}

// The reader thread's exit announcement; Wasmtime has no runtime_proc.
int32_t __wrap___waffle_rp_thread_exit(void) { return 0; }

int32_t __wrap___waffle_rp_fd_dup(uint32_t fd, uint32_t target, uint32_t flags) {
  assert(held && fd == DECOY && target == MOUNT);
  if (operation == COLD_DUP)
    return target;
  replace(DUP);
  return target;
}

static int lookup(const char *name) {
  const char *relative;
  return __wasilibc_find_abspath(name, NULL, &relative);
}

static void *reader(void *unused) {
  for (int i = 0; i < ROUNDS; ++i) {
    assert(!sem_wait(&enter));
    observing = 1;
    if (operation == CLOSE)
      __wasilibc_reset_preopens();
    if (operation == RENUMBER) {
      assert(lookup("/a/foo") == TARGET);
      assert(lookup("/old") == -1 && errno == ENOENT);
    } else {
      assert(lookup("/a/foo") == -1 && errno == ENOENT);
    }
    assert(!observing);
    assert(!sem_post(&done));
  }
  return NULL;
}

static void race(enum operation op) {
  operation = op;
  pthread_t thread;
  assert(!pthread_create(&thread, NULL, reader, NULL));
  for (int i = 0; i < ROUNDS; ++i) {
    mounted = 1;
    assert(lookup("/a/foo") == MOUNT);
    if (op == CLOSE)
      assert(close(MOUNT) == 0);
    if (op == DUP)
      assert(dup2(DECOY, MOUNT) == MOUNT);
    if (op == RENUMBER) {
      assert(__wasilibc_register_preopened_fd(TARGET, "/old") == 0);
      assert(__wasilibc_fd_renumber(MOUNT, TARGET) == 0);
    }
    assert(!sem_wait(&done));
    __wasilibc_reset_preopens();
  }
  assert(!pthread_join(thread, NULL));
}

int main(void) {
  assert(!sem_init(&enter, 0, 0));
  assert(!sem_init(&attempted, 0, 0));
  assert(!sem_init(&done, 0, 0));
  // An occupied replacement does not require eager discovery.
  assert(dup2(DECOY, MOUNT) == MOUNT);
  race(CLOSE);
  race(DUP);
  race(RENUMBER);
  assert(!sem_destroy(&done));
  assert(!sem_destroy(&attempted));
  assert(!sem_destroy(&enter));
}
