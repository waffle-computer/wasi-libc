// C11 <threads.h> on real WASI threads: once, mutexes, condition variables,
// thread results, thrd_exit and thread-specific storage destructors.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <threads.h>
#include <time.h>

#define WORKERS 8
#define ITEMS 1000
#define SLOTS 4

static void fail(const char *what) {
  fprintf(stderr, "FAIL: %s\n", what);
  exit(1);
}

static void check(int ok, const char *what) {
  if (!ok) fail(what);
}

static void start(thrd_t *thread, thrd_start_t entry, void *arg) {
  check(thrd_create(thread, entry, arg) == thrd_success, "thrd_create");
}

static int join(thrd_t thread) {
  int result = -1;
  check(thrd_join(thread, &result) == thrd_success, "thrd_join");
  return result;
}

static struct timespec after_ms(long ms) {
  struct timespec ts;
  check(timespec_get(&ts, TIME_UTC) == TIME_UTC, "timespec_get");
  ts.tv_sec += ms / 1000;
  ts.tv_nsec += ms % 1000 * 1000000L;
  if (ts.tv_nsec >= 1000000000L) {
    ts.tv_sec++;
    ts.tv_nsec -= 1000000000L;
  }
  return ts;
}

static int reached(const struct timespec *deadline) {
  struct timespec now;
  check(timespec_get(&now, TIME_UTC) == TIME_UTC, "timespec_get");
  return now.tv_sec > deadline->tv_sec ||
         (now.tv_sec == deadline->tv_sec && now.tv_nsec >= deadline->tv_nsec);
}

static once_flag once = ONCE_FLAG_INIT;
static atomic_int once_calls;
static atomic_int once_ready;

static void initialize(void) {
  atomic_fetch_add(&once_calls, 1);
  thrd_sleep(&(struct timespec){.tv_nsec = 20000000}, NULL);
  atomic_store(&once_ready, 1);
}

static int call_once_worker(void *arg) {
  (void)arg;
  call_once(&once, initialize);
  return atomic_load(&once_ready);
}

static void check_call_once(void) {
  thrd_t threads[WORKERS];
  for (int i = 0; i < WORKERS; i++) start(&threads[i], call_once_worker, NULL);
  for (int i = 0; i < WORKERS; i++) check(join(threads[i]) == 1, "call_once returned before init");
  call_once(&once, initialize);
  check(atomic_load(&once_calls) == 1, "call_once ran more than once");
}

static struct {
  mtx_t lock;
  cnd_t not_empty, not_full;
  int items[SLOTS];
  int head, count;
} queue;

static int producer(void *arg) {
  (void)arg;
  for (int value = 1; value <= ITEMS; value++) {
    check(mtx_lock(&queue.lock) == thrd_success, "producer mtx_lock");
    while (queue.count == SLOTS)
      check(cnd_wait(&queue.not_full, &queue.lock) == thrd_success, "cnd_wait not_full");
    queue.items[(queue.head + queue.count) % SLOTS] = value;
    queue.count++;
    check(cnd_signal(&queue.not_empty) == thrd_success, "cnd_signal");
    check(mtx_unlock(&queue.lock) == thrd_success, "producer mtx_unlock");
  }
  return 0;
}

static void check_producer_consumer(void) {
  check(mtx_init(&queue.lock, mtx_plain) == thrd_success, "mtx_init");
  check(cnd_init(&queue.not_empty) == thrd_success, "cnd_init");
  check(cnd_init(&queue.not_full) == thrd_success, "cnd_init");
  thrd_t thread;
  start(&thread, producer, NULL);
  long sum = 0;
  for (int received = 0; received < ITEMS; received++) {
    check(mtx_lock(&queue.lock) == thrd_success, "consumer mtx_lock");
    while (queue.count == 0)
      check(cnd_wait(&queue.not_empty, &queue.lock) == thrd_success, "cnd_wait not_empty");
    int value = queue.items[queue.head];
    queue.head = (queue.head + 1) % SLOTS;
    queue.count--;
    check(value == received + 1, "queue order");
    sum += value;
    check(cnd_broadcast(&queue.not_full) == thrd_success, "cnd_broadcast");
    check(mtx_unlock(&queue.lock) == thrd_success, "consumer mtx_unlock");
  }
  check(join(thread) == 0, "producer result");
  check(sum == (long)ITEMS * (ITEMS + 1) / 2, "producer-consumer sum");

  struct timespec deadline = after_ms(30);
  check(mtx_lock(&queue.lock) == thrd_success, "mtx_lock");
  check(cnd_timedwait(&queue.not_empty, &queue.lock, &deadline) == thrd_timedout,
        "cnd_timedwait timeout");
  check(reached(&deadline), "cnd_timedwait returned early");
  check(mtx_unlock(&queue.lock) == thrd_success, "mtx_unlock");
  cnd_destroy(&queue.not_empty);
  cnd_destroy(&queue.not_full);
  mtx_destroy(&queue.lock);
}

static int answer(void *arg) { return *(int *)arg; }

static _Noreturn void leave(int code) { thrd_exit(code); }

static int exits_early(void *arg) {
  (void)arg;
  leave(7);
}

static void check_results(void) {
  int value = 42;
  thrd_t thread;
  start(&thread, answer, &value);
  check(join(thread) == 42, "thrd_join result");
  start(&thread, exits_early, NULL);
  check(join(thread) == 7, "thrd_exit result");
  check(thrd_equal(thrd_current(), thrd_current()), "thrd_current");
}

static tss_t key;
static atomic_int destroyed;
static int slots[2];

static void destroy(void *value) {
  check(value == &slots[0] || value == &slots[1], "tss destructor value");
  *(int *)value = 1;
  atomic_fetch_add(&destroyed, 1);
}

static int set_and_return(void *arg) {
  check(tss_get(key) == NULL, "fresh thread tss value");
  check(tss_set(key, arg) == thrd_success, "tss_set");
  check(tss_get(key) == arg, "tss_get");
  return 0;
}

static int set_and_exit(void *arg) {
  check(tss_set(key, arg) == thrd_success, "tss_set");
  thrd_exit(0);
}

static int set_null(void *arg) {
  (void)arg;
  return tss_set(key, NULL) == thrd_success ? 0 : 1;
}

static void check_tss(void) {
  int main_value;
  check(tss_create(&key, destroy) == thrd_success, "tss_create");
  check(tss_set(key, &main_value) == thrd_success, "main tss_set");
  thrd_t thread;
  start(&thread, set_and_return, &slots[0]);
  check(join(thread) == 0, "tss returning thread");
  start(&thread, set_and_exit, &slots[1]);
  check(join(thread) == 0, "tss exiting thread");
  start(&thread, set_null, NULL);
  check(join(thread) == 0, "tss null thread");
  check(slots[0] == 1 && slots[1] == 1, "tss destructor did not run");
  check(atomic_load(&destroyed) == 2, "tss destructor count");
  check(tss_get(key) == &main_value, "main tss value changed");
  tss_delete(key);
}

static mtx_t timed;

static int timedlock_times_out(void *arg) {
  (void)arg;
  check(mtx_trylock(&timed) == thrd_busy, "mtx_trylock on held mutex");
  struct timespec deadline = after_ms(50);
  check(mtx_timedlock(&timed, &deadline) == thrd_timedout, "mtx_timedlock timeout");
  check(reached(&deadline), "mtx_timedlock returned early");
  return 0;
}

static int timedlock_acquires(void *arg) {
  (void)arg;
  struct timespec deadline = after_ms(60000);
  check(mtx_timedlock(&timed, &deadline) == thrd_success, "mtx_timedlock acquire");
  return mtx_unlock(&timed);
}

static void check_timedlock(void) {
  check(mtx_init(&timed, mtx_timed) == thrd_success, "mtx_init timed");
  check(mtx_lock(&timed) == thrd_success, "mtx_lock timed");
  thrd_t thread;
  start(&thread, timedlock_times_out, NULL);
  check(join(thread) == 0, "timedlock timeout thread");
  start(&thread, timedlock_acquires, NULL);
  thrd_sleep(&(struct timespec){.tv_nsec = 20000000}, NULL);
  check(mtx_unlock(&timed) == thrd_success, "mtx_unlock timed");
  check(join(thread) == thrd_success, "timedlock acquire thread");
  mtx_destroy(&timed);

  mtx_t recursive;
  check(mtx_init(&recursive, mtx_plain | mtx_recursive) == thrd_success, "mtx_init recursive");
  check(mtx_lock(&recursive) == thrd_success, "recursive lock");
  check(mtx_trylock(&recursive) == thrd_success, "recursive relock");
  check(mtx_unlock(&recursive) == thrd_success && mtx_unlock(&recursive) == thrd_success,
        "recursive unlock");
  mtx_destroy(&recursive);
}

int main(void) {
  check_call_once();
  check_producer_consumer();
  check_results();
  check_tss();
  check_timedlock();
  puts("c11 threads ok");
  return 0;
}
