// Cancellation in the waits on a named semaphore, over waffle-process.o's own
// hook. This file defines the runtime_fs.sem_wait import, which would block on
// Waffle, and wraps the hook so that a cancel arrives at its entry. There an
// interrupt checkpoint can claim SIGCANCEL, so the hook must test for the
// cancel itself before the import. Masked cancellation reports ECANCELED
// instead of ending the thread, so one thread is enough.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <wasi/api.h>

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);          \
      _Exit(1);                                                                \
    }                                                                          \
  } while (0)

// The mark sem_open writes into __val[2] (waffle_sem_named.h).
#define NAMED_MARK 0x4d455357
#define BAD_NSEC 1000000000

static int host_waits;
static int cancels_at_entry;

uint32_t __waffle_runtime_fs_sem_wait(uint32_t id, uint32_t mode, int64_t deadline_ns) {
  (void)id;
  (void)mode;
  (void)deadline_ns;
  host_waits++;
  return 0;
}

int __waffle_runtime_signal(int sig, int how) {
  (void)sig;
  (void)how;
  return 0;
}

__wasi_errno_t __real___waffle_sem_wait_hook(uint32_t id, uint32_t mode, int64_t deadline_ns);
__wasi_errno_t __wrap___waffle_sem_wait_hook(uint32_t id, uint32_t mode, int64_t deadline_ns) {
  if (cancels_at_entry)
    CHECK(pthread_cancel(pthread_self()) == 0);
  return __real___waffle_sem_wait_hook(id, mode, deadline_ns);
}

static void canceled(void *unused) {
  (void)unused;
  CHECK(host_waits == 1);
  puts("sem_cancel ok");
  fflush(stdout);
  _Exit(0);
}

int main(int argc, char **argv) {
  (void)argv;
  // Links sem_open's object, which has the named waits. Never opened here.
  if (argc > 1)
    return sem_open("unused", O_CREAT, 0600, 0) == SEM_FAILED;
  sem_t sem = {.__val = {0, 0, NAMED_MARK, 1}};
  CHECK(sem_wait(&sem) == 0 && host_waits == 1);

  pthread_setcancelstate(PTHREAD_CANCEL_MASKED, NULL);
  cancels_at_entry = 1;
  CHECK(sem_wait(&sem) == -1 && errno == ECANCELED && host_waits == 1);
  cancels_at_entry = 0;

  // As in musl, a cancel that is already pending acts before a bad time.
  struct timespec bad = {.tv_nsec = BAD_NSEC};
  pthread_cleanup_push(canceled, NULL);
  pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
  sem_timedwait(&sem, &bad);
  pthread_cleanup_pop(0);
  CHECK(!"a pending cancel did not act");
}
