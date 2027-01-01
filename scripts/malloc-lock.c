// Hold malloc's lock inside sbrk until other threads sleep for it. The scripted
// host defers signals and resumes a fork as Waffle does.
//
// "waiters" ends, cancels and interrupts threads that sleep for the lock.
// "parent" and "child" fork while one thread holds it and another one sleeps.
// "load" lets four threads allocate at the same time.
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wasi/waffle_signal_modes.h>

enum {
  CHILD_PID = 17,
  THREADS = 4,
  EARLY_WAKES = 3,
  ROUNDS = 20000,
  KEPT = 32,
  GROWTH = 1 << 20,
  SMALL = 64,
};
#define HANG_NS (10 * INT64_C(1000000000))

enum ending { RETURNS, EXITS, IS_CANCELED };

struct waiter {
  enum ending ending;
  int has_allocated;
  pthread_t thread;
};

static sem_t held, go;
static int sleepers, wanted, inside, resume_result;
static _Thread_local int holds, allocates, early_wakes, deferred, pending, handled;

static void require(int ok) {
  if (!ok) __builtin_trap();
}

extern int32_t __waffle_signal_dispatch(void);
static void deliver(void) {
  if (!pending) return;
  deferred++;
  __waffle_signal_dispatch();
  deferred--;
}

int __waffle_runtime_signal(int sig, int mode) {
  if (sig) return 0;
  if (mode == RP_SIGNAL_CRITICAL_ENTER) deferred++;
  if (mode == RP_SIGNAL_CRITICAL_EXIT || mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH) deferred--;
  require(deferred >= 0);
  if (mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH && !deferred) deliver();
  return 0;
}
int32_t __waffle_rp_signal(int32_t sig, int32_t mode) {
  return __waffle_runtime_signal(sig, mode);
}
int __waffle_runtime_claim_signal(void *info) {
  int sig = pending;
  pending = 0;
  return sig;
}
int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  if (old) *old = 0;
  return 0;
}
int __waffle_thread_kill_hook(int local, int sig) { return 0; }
int32_t __waffle_rp_fork_reserve(void) { return 0; }
int32_t __wafflify_suspend(int32_t arena, int32_t len) { return 1; }
int32_t __waffle_rp_fork_resume(void) { return resume_result; }

void *__real_sbrk(intptr_t);
void *__wrap_sbrk(intptr_t increment) {
  if (!increment || !holds) return __real_sbrk(increment);
  holds = 0;
  __atomic_store_n(&inside, 1, __ATOMIC_SEQ_CST);
  require(!sem_post(&held));
  for (;;) {
    int seen = __atomic_load_n(&sleepers, __ATOMIC_SEQ_CST);
    if (seen >= wanted) break;
    // 2 is a timeout: nobody sleeps for the lock.
    require(__builtin_wasm_memory_atomic_wait32(&sleepers, seen, HANG_NS) != 2);
  }
  __atomic_store_n(&inside, 0, __ATOMIC_SEQ_CST);
  return __real_sbrk(increment);
}

static void add_sleeper(void) {
  __atomic_add_fetch(&sleepers, 1, __ATOMIC_SEQ_CST);
  __builtin_wasm_memory_atomic_notify(&sleepers, (unsigned)-1);
}

int __real___wasilibc_futex_wait(volatile int *, int, clockid_t, const struct timespec *, unsigned);
int __wrap___wasilibc_futex_wait(volatile int *word, int value, clockid_t clock,
                                 const struct timespec *deadline, unsigned flags) {
  if (!allocates) return __real___wasilibc_futex_wait(word, value, clock, deadline, flags);
  // A signal that comes during the wait ends it, although the lock is still held.
  // Its handler has to wait, because it allocates.
  if (early_wakes) {
    early_wakes--;
    pending = SIGUSR1;
    deliver();
    require(pending && !handled);
    return 0;
  }
  add_sleeper();
  return __real___wasilibc_futex_wait(word, value, clock, deadline, flags);
}

static void *hold(void *arg) {
  holds = 1;
  void *block = malloc(GROWTH);
  require(block && !holds);
  return block;
}

static pthread_t start_holder(int count) {
  pthread_t holder;
  wanted = count;
  require(!pthread_create(&holder, NULL, hold, NULL));
  require(!sem_wait(&held));
  return holder;
}

static void wait_for_sleepers(int count) {
  const struct timespec pause = {.tv_nsec = 1000000};
  while (__atomic_load_n(&sleepers, __ATOMIC_SEQ_CST) < count) nanosleep(&pause, NULL);
}

static void handle(int sig) {
  void *block = malloc(SMALL);
  require(block != NULL);
  free(block);
  handled++;
}

static void allocate_asleep(void) {
  allocates = 1;
  void *block = malloc(SMALL);
  // Waking up early isn't getting the lock.
  require(block && !__atomic_load_n(&inside, __ATOMIC_SEQ_CST));
  allocates = 0;
  free(block);
}

static void *wait_for_lock(void *arg) {
  struct waiter *self = arg;
  require(!sem_wait(&go));
  early_wakes = EARLY_WAKES;
  allocate_asleep();
  require(handled == 1);
  // It can only be canceled from here on, not inside malloc.
  self->has_allocated = 1;
  if (self->ending == EXITS) pthread_exit(NULL);
  if (self->ending == IS_CANCELED) pthread_testcancel();
  require(self->ending == RETURNS);
  return NULL;
}

static void check_waiters(void) {
  struct waiter waiters[] = {{IS_CANCELED}, {EXITS}, {RETURNS}, {IS_CANCELED}, {RETURNS}};
  enum { COUNT = sizeof waiters / sizeof waiters[0] };
  // pthread_create allocates, so they start before the lock is held.
  for (int i = 0; i < COUNT; i++)
    require(!pthread_create(&waiters[i].thread, NULL, wait_for_lock, &waiters[i]));
  pthread_t holder = start_holder(COUNT + 1);
  for (int i = 0; i < COUNT; i++) require(!sem_post(&go));
  wait_for_sleepers(COUNT);
  for (int i = 0; i < COUNT; i++)
    if (waiters[i].ending == IS_CANCELED) require(!pthread_cancel(waiters[i].thread));
  // The holder goes on when it has counted this one too.
  add_sleeper();
  for (int i = 0; i < COUNT; i++) {
    void *result;
    require(!pthread_join(waiters[i].thread, &result));
    require((result == PTHREAD_CANCELED) == (waiters[i].ending == IS_CANCELED));
    require(waiters[i].has_allocated);
  }
  require(!pthread_join(holder, NULL));
}

static void *sleep_after_fork(void *arg) {
  wait_for_sleepers(1);
  allocate_asleep();
  return arg;
}

// fork sleeps for the lock first. The holder wakes it while the other thread still sleeps.
static void check_fork(int child) {
  pthread_t waiter;
  require(!pthread_create(&waiter, NULL, sleep_after_fork, NULL));
  pthread_t holder = start_holder(2);
  resume_result = child ? 0 : CHILD_PID;
  allocates = 1;
  require(fork() == resume_result);
  allocates = 0;
  // In the child the other threads are gone, and nobody wakes this one.
  free(malloc(GROWTH));
  free(malloc(SMALL));
  if (child) {
    puts("malloc lock ok");
    fflush(stdout);
    _Exit(0);
  }
  require(!pthread_join(waiter, NULL) && !pthread_join(holder, NULL));
}

static void *load(void *arg) {
  unsigned char *kept[KEPT] = {0};
  unsigned char own = (unsigned char)(uintptr_t)arg;
  for (unsigned i = 0; i < ROUNDS; i++) {
    unsigned k = i * 7 % KEPT, size = 1 + i * 31 % 300;
    require(!kept[k] || (kept[k][0] == own && kept[k][kept[k][1] + 1] == own));
    free(kept[k]);
    kept[k] = malloc(size + 2);
    require(kept[k] != NULL);
    memset(kept[k], own, size + 2);
    kept[k][1] = size < 256 ? size : 255;
  }
  for (int k = 0; k < KEPT; k++) free(kept[k]);
  return NULL;
}

static void check_load(void) {
  pthread_t threads[THREADS];
  for (int i = 0; i < THREADS; i++)
    require(!pthread_create(&threads[i], NULL, load, (void *)(uintptr_t)(i + 1)));
  for (int i = 0; i < THREADS; i++) require(!pthread_join(threads[i], NULL));
}

int main(int argc, char **argv) {
  require(argc == 2 && !sem_init(&held, 0, 0) && !sem_init(&go, 0, 0));
  require(signal(SIGUSR1, handle) != SIG_ERR);
  if (!strcmp(argv[1], "waiters")) check_waiters();
  if (!strcmp(argv[1], "parent")) check_fork(0);
  if (!strcmp(argv[1], "child")) check_fork(1);
  if (!strcmp(argv[1], "load")) check_load();
  puts("malloc lock ok");
}
