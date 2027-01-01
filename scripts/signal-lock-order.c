// Script signal delivery at lock and import boundaries. Unlike a stress
// loop this also checks the start and end of each protected interval.
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#ifdef __wasm_atomics__
#include <pthread.h>
#include <setjmp.h>
#include <wasi/waffle_fork_call.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wasi/api.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/libc.h>
#include <wasi/waffle_signal_lock.h>
#include <wasi/waffle_signal_modes.h>

enum { ROOT = 3, ALIAS, OTHER, BAD_FD = 999 };
static int depth, guarded, held, pending, handled, installing;
static int armed;
#ifdef __wasm_atomics__
enum jump_kind { NO_JUMP, OUTER, INNER };
static volatile sig_atomic_t jumping;
static sigjmp_buf outside, inside;
static int prepares;
static void prepare(void) { prepares++; }
int __wrap___waffle_runtime_signal(int, int);
int32_t __waffle_rp_signal(int32_t sig, int32_t mode) {
  return __wrap___waffle_runtime_signal(sig, mode);
}
int32_t __waffle_rp_fork_reserve(void) { return -EAGAIN; }
int32_t __waffle_rp_fork_call(const void *record) { return -EAGAIN; }
static int child(void *argument) { return 0; }
#endif
extern int32_t __waffle_signal_dispatch(void);

static void deliver(void) {
  if (depth || !pending) return;
  // The host enters a critical section before invoking the export and
  // restores its old depth even if the guest claimed nothing.
  depth++;
  __waffle_signal_dispatch();
  depth = 0;
}

int __wrap___waffle_runtime_signal(int sig, int mode) {
  if (sig) return 0;
  if (mode == RP_SIGNAL_CRITICAL_ENTER) {
    depth++;
    return 0;
  }
  assert(mode == RP_SIGNAL_CRITICAL_EXIT || mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH);
  assert(depth > 0);
  depth--;
  if (mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH) deliver();
  return 0;
}

int __wrap___waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  if (old) *old = 0;
  return 0;
}

int __wrap___waffle_runtime_claim_signal(void *info) {
  assert(!held && pending);
  pending = 0;
  return SIGUSR1;
}

#ifdef __wasm_atomics__
static void refused(void) {
  int before = prepares;
  assert(fork() == -1 && errno == ENOSYS && prepares == before);
  errno = 0;
  assert(__waffle_fork_call(child, NULL) == -1 && errno == ENOSYS && prepares == before);
}

static void jump_from_handler(void) {
  refused();
  if (jumping == INNER) siglongjmp(inside, 1);
  if (!sigsetjmp(inside, 1)) {
    jumping = INNER;
    pending = 1;
    deliver();
    assert(0 && "nested handler did not escape");
  }
  refused();
  siglongjmp(outside, 1);
}

static void check_fork(void) {
  assert(!pthread_atfork(prepare, NULL, NULL));
  if (!sigsetjmp(outside, 1)) {
    jumping = OUTER;
    pending = 1;
    deliver();
    assert(0 && "outer handler did not escape");
  }
  jumping = NO_JUMP;
  assert(fork() == -1 && errno == EAGAIN && prepares == 1);
  assert(__waffle_fork_call(child, NULL) == -1 && errno == EAGAIN && prepares == 2);
}
#endif

static void handler(int sig) {
#ifdef __wasm_atomics__
  if (jumping) jump_from_handler();
  refused();
#endif
  assert(!depth && !guarded && !held && sig == SIGUSR1);
  assert(close(BAD_FD) == -1 && errno == EBADF);
  handled++;
  errno = EDOM;
}

static void install(void) {
  struct sigaction action = {.sa_handler = handler};
  assert(!sigaction(SIGUSR1, &action, NULL));
}

#ifdef __wasm_atomics__
static int lists;
void __real___tl_lock(void);
void __real___tl_unlock(void);

void __wrap___tl_lock(void) {
  assert(guarded || depth);
  __real___tl_lock();
  lists++;
}

void __wrap___tl_unlock(void) {
  assert(guarded || depth);
  __real___tl_unlock();
}

int32_t __wrap___wasi_thread_spawn(void *arg) { return -EAGAIN; }
static void *unused(void *arg) { __builtin_trap(); }

static void check_list(void) {
  int before = lists;
  pthread_t peer;
  assert(pthread_create(&peer, NULL, unused, NULL) == EAGAIN);
  assert(lists > before && !depth);
  before = lists;
  pthread_key_t key;
  assert(!pthread_key_create(&key, NULL));
  assert(!pthread_key_delete(key));
  assert(lists > before && !depth);
  before = lists;
  char name[16];
  assert(pthread_getname_np(NULL, name, sizeof name) == ESRCH);
  assert(lists > before && !depth);
}

extern volatile int __waffle_preopens_lock;
void __real___lock(volatile int *);
void __real___unlock(volatile int *);

void __wrap___lock(volatile int *word) {
  if (word == &__waffle_preopens_lock) {
    assert(guarded || depth);
    held++;
  }
  __real___lock(word);
}

void __wrap___unlock(volatile int *word) {
  __real___unlock(word);
  if (word != &__waffle_preopens_lock) return;
  assert(held && (guarded || depth));
  held--;
}
#endif

// Interrupt real allocator calls just after the guard starts. The host
// must see the signal still unclaimed until the allocator's matching exit.
static int heap_armed;
void __real___waffle_signal_lock_enter(void);
void __real___waffle_signal_lock_leave(void);
void __wrap___waffle_signal_lock_enter(void) {
  __real___waffle_signal_lock_enter();
  guarded++;
  if (!heap_armed) return;
  heap_armed = 0;
  pending = 1;
  deliver();
  assert(pending && !depth);
}

void __wrap___waffle_signal_lock_leave(void) {
  assert(guarded);
  guarded--;
  __real___waffle_signal_lock_leave();
}

static void interrupt(void) {
  if (!armed) return;
  armed = 0;
  // Model a peer installing the first handler after this thread entered.
  assert(guarded && !depth);
  if (installing) install();
  pending = 1;
  deliver();
  assert(pending);
}

__wasi_errno_t __wrap___wasi_fd_prestat_get(__wasi_fd_t fd, __wasi_prestat_t *out) {
  interrupt();
  if (fd != ROOT) return __WASI_ERRNO_BADF;
  out->tag = __WASI_PREOPENTYPE_DIR;
  out->u.dir.pr_name_len = 1;
  return 0;
}

__wasi_errno_t __wrap___wasi_fd_prestat_dir_name(__wasi_fd_t fd, uint8_t *name,
                                                 __wasi_size_t len) {
  assert(fd == ROOT && len == 1 && guarded);
  *name = '/';
  return 0;
}

__wasi_errno_t __real___wasi_fd_fdstat_get(__wasi_fd_t, __wasi_fdstat_t *);
__wasi_errno_t __wrap___wasi_fd_fdstat_get(__wasi_fd_t fd, __wasi_fdstat_t *out) {
  if (fd < ROOT) return __real___wasi_fd_fdstat_get(fd, out);
  assert(guarded || depth);
  return __WASI_ERRNO_BADF;
}

__wasi_errno_t __wrap___wasi_fd_close(__wasi_fd_t fd) {
  if (fd == BAD_FD) return __WASI_ERRNO_BADF;
  interrupt();
  return 0;
}

__wasi_errno_t __wrap___wasi_fd_renumber(__wasi_fd_t fd, __wasi_fd_t target) {
  interrupt();
  return 0;
}

int32_t __wrap___waffle_rp_fd_dup(uint32_t fd, uint32_t target, uint32_t flags) {
  interrupt();
  return target;
}

static char *stack_pointer(void) {
  char *pointer;
  __asm__(".globaltype __stack_pointer, i32\n"
          "global.get __stack_pointer\n"
          "local.set %0" : "=r"(pointer));
  return pointer;
}

// LLVM keeps the locals of a small function that calls nothing below the
// stack pointer: up to 128 bytes, and up to 112 more when they are aligned to
// 128. A handler runs at a loop check there too, and must leave them and the
// pointer alone.
__attribute__((__noinline__)) static void check_below_stack(void) {
  enum { BELOW = 128 + 112, MARK = 0xa5 };
  char *before = stack_pointer();
  volatile unsigned char *below = (unsigned char *)before - BELOW;
  for (int at = 0; at < BELOW; at++) below[at] = MARK;
  pending = 1;
  deliver();
  int kept = 0;
  for (int at = 0; at < BELOW; at++) kept += below[at] == MARK;
  assert(kept == BELOW && stack_pointer() == before);
}

static void check(int count) {
  assert(errno == ERANGE);
  assert(handled == count && !armed && !pending && !depth && !guarded && !held);
}

int main(void) {
  errno = ERANGE;
  installing = armed = 1;
  __wasilibc_populate_preopens();
  installing = 0;
  check(1);

  assert(!__wasilibc_register_preopened_fd(ALIAS, "/alias"));
  armed = 1;
  assert(!__wasilibc_fd_renumber(ALIAS, OTHER));
  check(2);
  const char *relative;
  assert(__wasilibc_find_abspath("/alias/x", NULL, &relative) == OTHER);
  armed = 1;
  assert(dup2(ROOT, OTHER) == OTHER);
  check(3);
  assert(__wasilibc_find_abspath("/alias/x", NULL, &relative) == ROOT);
  armed = 1;
  assert(!close(ROOT));
  check(4);

  pending = 1;
  struct sigaction old;
  assert(!sigaction(SIGUSR1, NULL, &old) && old.sa_handler == handler);
  check(5);

  heap_armed = 1;
  void *volatile ptr = malloc(32);
  assert(ptr && !heap_armed);
  check(6);
  heap_armed = 1;
  free(ptr);
  assert(!heap_armed);
  check(7);
  check_below_stack();
  check(8);
#ifdef __wasm_atomics__
  check_list();
  check_fork();
#endif
  puts("signal lock order ok");
}
