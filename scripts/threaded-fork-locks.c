// Observe the real libc locks without referencing lock_ptc's own symbols:
// pulling its archive member in from this test would mask a weak no-op link.
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static pthread_rwlock_t *gate;
static pthread_mutex_t *registry;
static pthread_t result;
static void *mapping;
static int creating, setup, reserved, released;
static int reader_pending, writer_waited;
static int reserve_result = -EAGAIN, resume_result;

enum attempt { ALLOCATION_FAILURE, SPAWN_FAILURE, SUCCESS };
static enum attempt attempt;

static void require(int condition) {
  if (!condition) __builtin_trap();
}

int __real_pthread_rwlock_rdlock(pthread_rwlock_t *);
int __real_pthread_rwlock_wrlock(pthread_rwlock_t *);
int __real_pthread_rwlock_unlock(pthread_rwlock_t *);
int __real___pthread_mutex_lock(pthread_mutex_t *);
FILE **__real___ofl_lock(void);
void *__real_malloc(size_t);
void __real_free(void *);

static void reader_held(void) {
  require(gate && pthread_rwlock_trywrlock(gate) == EBUSY);
}

static void writer_held(void) {
  require(gate && pthread_rwlock_tryrdlock(gate) == EBUSY);
  require(registry && pthread_mutex_trylock(registry) == EBUSY);
}

static void unlocked(void) {
  require(gate && !pthread_rwlock_trywrlock(gate));
  require(!pthread_rwlock_unlock(gate));
  require(registry && !pthread_mutex_trylock(registry));
  require(!pthread_mutex_unlock(registry));
}

int __wrap___pthread_mutex_lock(pthread_mutex_t *m) {
  registry = m;
  return __real___pthread_mutex_lock(m);
}

int __wrap_pthread_rwlock_wrlock(pthread_rwlock_t *rw) {
  require(!gate || gate == rw);
  gate = rw;
  return __real_pthread_rwlock_wrlock(rw);
}

int __wrap_pthread_rwlock_rdlock(pthread_rwlock_t *rw) {
  require(gate == rw);
  return __real_pthread_rwlock_rdlock(rw);
}

int __wrap_pthread_rwlock_unlock(pthread_rwlock_t *rw) {
  require(gate == rw);
  if (creating) {
    require((result != NULL) == (attempt == SUCCESS));
    require(!mapping || attempt == SUCCESS);
    released++;
    // Leave the successful creator at its last instruction until fork waits.
    if (attempt == SUCCESS) {
      reader_pending = 1;
      return 0;
    }
  }
  return __real_pthread_rwlock_unlock(rw);
}

// The single-instance harness schedules the pending reader release at
// the real writer's wait boundary. No host clock or concurrent Worker.
int __wrap___timedwait(volatile int *word, int value, clockid_t clock,
                       const struct timespec *deadline, int private_wait) {
  require(reader_pending && !writer_waited && reserved == 1);
  require((void *)word == (void *)gate && result != NULL);
  reader_pending = 0;
  writer_waited++;
  return __real_pthread_rwlock_unlock(gate);
}

FILE **__wrap___ofl_lock(void) {
  if (creating) {
    reader_held();
    setup++;
  }
  return __real___ofl_lock();
}

void *__wrap_malloc(size_t size) {
  if (!creating) return __real_malloc(size);
  reader_held();
  if (attempt == ALLOCATION_FAILURE) return NULL;
  mapping = __real_malloc(size);
  return mapping;
}

void __wrap_free(void *p) {
  if (creating && p && p == mapping) {
    reader_held();
    mapping = NULL;
  }
  __real_free(p);
}

int32_t __wrap___wasi_thread_spawn(void *arg) {
  reader_held();
  require(mapping != NULL && attempt != ALLOCATION_FAILURE);
  return attempt == SUCCESS ? 2 : -EAGAIN;
}

int32_t __waffle_rp_signal(int32_t sig, int32_t mode) { return 0; }
int32_t __waffle_rp_fork_reserve(void) {
  writer_held();
  reserved++;
  return reserve_result;
}
int32_t __wafflify_suspend(int32_t arena, int32_t len) {
  writer_held();
  return 1;
}
int32_t __waffle_rp_fork_resume(void) {
  writer_held();
  return resume_result;
}

static void *unused(void *arg) { __builtin_trap(); }

static void check_creation(enum attempt outcome) {
  attempt = outcome;
  creating = 1;
  released = 0;
  int rc = pthread_create(&result, NULL, unused, NULL);
  creating = 0;
  require(rc == (outcome == SUCCESS ? 0 : EAGAIN));
  require(released == 1);
  if (!reader_pending) unlocked();
}

static void create_first_peer(void) {
  if (result) return;
  check_creation(ALLOCATION_FAILURE);
  require(setup == 1);
  check_creation(SPAWN_FAILURE);
  check_creation(SUCCESS);
}

int main(void) {
  // Prove both locks are active before the first pthread, even when need_locks is zero.
  require(fork() == -1 && errno == EAGAIN && reserved == 1);
  unlocked();
  // The writer excludes readers until resume. Both the parent unlock and
  // the child reset must leave both locks available before user callbacks.
  require(!pthread_atfork(create_first_peer, unlocked, unlocked));
  reserve_result = 0;
  resume_result = -ENOMEM;
  require(fork() == -1 && errno == ENOMEM);
  require(writer_waited == 1 && !reader_pending);
  resume_result = 42;
  require(fork() == resume_result);
  resume_result = 0;
  require(fork() == 0 && reserved == 4);
  unlocked();
  return 0;
}
