// A signal handler ends sem_wait and sem_timedwait with EINTR, as on Linux.
//
// Waffle returns a thread's memory.atomic.wait32 with "woken" once the handler
// has run, and the dispatcher has counted the handler. Wasmtime delivers no
// signals, so this test does both from another thread: it counts a handler for
// the waiter and wakes its semaphore word.
#include <errno.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "pthread_impl.h"

#define FAR_SECONDS 100
#define RESTARTED_HANDLERS 20
#define SETTLE_NS 20000000
#define POLL_NS 1000000

enum handler { RESTARTS, INTERRUPTS };

struct waiter {
  pthread_t thread;
  sem_t *sem;
  int timed;
  atomic_int returned;
  int error;
};

static void fail(const char *what) {
  printf("FAIL: %s\n", what);
  fflush(stdout);
  _Exit(1);
}

static void expect(int condition, const char *what) {
  if (!condition) fail(what);
}

static void pause_for(long ns) {
  nanosleep(&(struct timespec){0, ns}, NULL);
}

static void count_handler(pthread_t thread, enum handler handler) {
  struct __pthread *self = (struct __pthread *)thread;
  self->handlers_run++;
  if (handler == INTERRUPTS) self->handlers_unrestarted++;
}

static void *wait_once(void *arg) {
  struct waiter *waiter = arg;
  struct timespec deadline;
  clock_gettime(CLOCK_REALTIME, &deadline);
  deadline.tv_sec += FAR_SECONDS;
  int result = waiter->timed ? sem_timedwait(waiter->sem, &deadline) : sem_wait(waiter->sem);
  waiter->error = result ? errno : 0;
  atomic_store(&waiter->returned, 1);
  return NULL;
}

static void start(struct waiter *waiter, sem_t *sem, int timed) {
  *waiter = (struct waiter){.sem = sem, .timed = timed};
  expect(!pthread_create(&waiter->thread, NULL, wait_once, waiter), "pthread_create");
}

static void join(struct waiter *waiter) {
  expect(!pthread_join(waiter->thread, NULL), "pthread_join");
}

// Runs handlers until one ends the wait. One that runs before the wait begins
// does not.
static void interrupted(enum handler handler, int timed, const char *what) {
  sem_t sem;
  struct waiter waiter;
  sem_init(&sem, 0, 0);
  start(&waiter, &sem, timed);
  while (!atomic_load(&waiter.returned)) {
    count_handler(waiter.thread, handler);
    __wake(sem.__val, 1, 1);
    pause_for(POLL_NS);
  }
  join(&waiter);
  expect(waiter.error == EINTR, what);
}

static void restarted(void) {
  sem_t sem;
  struct waiter waiter;
  sem_init(&sem, 0, 0);
  start(&waiter, &sem, 0);
  for (int i = 0; i < RESTARTED_HANDLERS; ++i) {
    pause_for(POLL_NS);
    count_handler(waiter.thread, RESTARTS);
    __wake(sem.__val, 1, 1);
  }
  pause_for(SETTLE_NS);
  expect(!atomic_load(&waiter.returned), "a handler with SA_RESTART ended sem_wait");
  sem_post(&sem);
  join(&waiter);
  expect(waiter.error == 0, "sem_wait failed after a handler with SA_RESTART");
}

static void earlier_handler(void) {
  sem_t sem;
  struct waiter waiter = {.sem = &sem};
  sem_init(&sem, 0, 1);
  count_handler(pthread_self(), INTERRUPTS);
  wait_once(&waiter);
  expect(waiter.error == 0, "a handler that ran before sem_wait ended it");
}

// The post wakes one waiter, which a handler interrupts at the same time. That
// waiter leaves the unit, so the other must wake to take it.
static void passes_the_wake_on(void) {
  sem_t sem;
  struct waiter first, second;
  sem_init(&sem, 0, 0);
  start(&first, &sem, 0);
  pause_for(SETTLE_NS);
  start(&second, &sem, 0);
  pause_for(SETTLE_NS);
  count_handler(first.thread, INTERRUPTS);
  sem_post(&sem);
  join(&first);
  if (!first.error) sem_post(&sem);
  join(&second);
  expect(second.error == 0, "the second waiter did not take the unit");
}

int main(void) {
  interrupted(INTERRUPTS, 0, "a handler did not end sem_wait");
  interrupted(INTERRUPTS, 1, "a handler did not end sem_timedwait");
  interrupted(RESTARTS, 1, "a handler with SA_RESTART did not end sem_timedwait");
  restarted();
  earlier_handler();
  passes_the_wake_on();
  puts("sem eintr ok");
  return 0;
}
