// Run the same calls on Linux and Waffle. Keep a peer alive so libc actually
// takes its locks. On Waffle link with --wrap=__wasi_fd_close as well as
// waffle-process.o. The wrapper forces a main-thread checkpoint inside the
// section, since a signal queued before close can run at function entry.
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { TARGET = 20, HANDLER_TARGET, BAD_FD = 999 };
static volatile sig_atomic_t calls, nested, jump;
static sigjmp_buf resume;
static sem_t finish;

#ifdef __wasi__
#include <wasi/api.h>
#include <wasi/libc.h>
__attribute__((import_module("runtime_proc"), import_name("thread_kill")))
int thread_kill(int, int);
__attribute__((import_module("runtime_proc"), import_name("thread_id_of")))
int thread_id_of(int);
enum { MAIN = 1, FIRST_WORKER = 2, CHECKPOINT_INTERVAL = 4096 };
static int local;
static int inside_close, cancel_in_close;

static void pend(int sig) {
  // Unlike pthread_kill this leaves delivery to the next call.
  assert(thread_kill(local, sig) == 0);
}

__wasi_errno_t __real___wasi_fd_close(__wasi_fd_t);
__wasi_errno_t __wrap___wasi_fd_close(__wasi_fd_t fd) {
  if (cancel_in_close) {
    cancel_in_close = 0;
    assert(!pthread_cancel(pthread_self()));
  }
  if (inside_close) {
    inside_close = 0;
    pend(SIGUSR1);
    // Wafflify counts loop headers. Cross a full interval so the host
    // checks for signals here regardless of the countdown on entry.
#pragma clang loop unroll(disable)
    for (volatile int tick = 0; tick < CHECKPOINT_INTERVAL; tick++) {}
  }
  return __real___wasi_fd_close(fd);
}
#else
static void pend(int sig) { assert(!pthread_kill(pthread_self(), sig)); }
#endif

static void handle(int sig) {
#ifndef __wasi__
  int saved = errno;
#endif
  assert(close(BAD_FD) == -1 && errno == EBADF);
  if (sig == SIGUSR2) {
    nested++;
  } else {
    calls++;
    if (jump) siglongjmp(resume, 1);
    int fd = open("/", O_RDONLY | O_DIRECTORY);
    assert(fd >= 0);
    pend(SIGUSR2);
    assert(dup2(fd, HANDLER_TARGET) == HANDLER_TARGET);
    assert(calls == nested);
    assert(!close(HANDLER_TARGET) && !close(fd));
  }
#ifdef __wasi__
  // Waffle's dispatcher restores the interrupted errno itself.
  errno = EDOM;
#else
  errno = saved;
#endif
}

static void exercise(void) {
#ifdef __wasi__
  inside_close = 1;
#else
  pend(SIGUSR1);
#endif
  int rc = close(BAD_FD);
  assert(calls == 1 && nested == 1 && rc == -1 && errno == EBADF);

  int fd = open("/", O_RDONLY | O_DIRECTORY);
  assert(fd >= 0);
#ifdef __wasi__
  __wasilibc_reset_preopens();
#endif
  errno = ERANGE;
  pend(SIGUSR1);
  rc = close(fd);
  assert(calls == 2 && rc == 0 && errno == ERANGE);

  pend(SIGUSR1);
  rc = dup2(STDOUT_FILENO, TARGET);
  assert(calls == 3 && rc == TARGET && errno == ERANGE);

  pend(SIGUSR1);
  rc = dup3(STDOUT_FILENO, TARGET, O_CLOEXEC);
  assert(calls == 4 && rc == TARGET && errno == ERANGE);

  pend(SIGUSR1);
  rc = close(TARGET);
  assert(calls == 5 && nested == 5 && !rc);

  if (!sigsetjmp(resume, 1)) {
    jump = 1;
#ifdef __wasi__
    inside_close = 1;
#else
    pend(SIGUSR1);
#endif
    close(BAD_FD);
    assert(0 && "handler did not jump");
  }
  jump = 0;
  assert(calls == 6 && close(BAD_FD) == -1 && errno == EBADF);
  pend(SIGUSR2);
  rc = close(BAD_FD);
  assert(nested == 6 && rc == -1 && errno == EBADF);
}

// A request during close must wait until the next point. Both cleanup
// and the surviving thread must be able to take the same lock afterwards.
static int cleaned;
static void cleanup(void *arg) {
  assert(close(BAD_FD) == -1 && errno == EBADF);
  sig_atomic_t before = nested;
  assert(!raise(SIGUSR2) && nested == before + 1);
  cleaned++;
}

static void cancel_after_close(void) {
  pthread_cleanup_push(cleanup, NULL);
#ifdef __wasi__
  cancel_in_close = 1;
#endif
  assert(close(BAD_FD) == -1 && errno == EBADF);
#ifndef __wasi__
  assert(!pthread_cancel(pthread_self()));
#endif
  pthread_testcancel();
  pthread_cleanup_pop(0);
  assert(0 && "cancel was lost");
}

static void *worker(void *arg) {
  if (!arg) {
    assert(!sem_wait(&finish));
    return NULL;
  }
#ifdef __wasi__
  local = FIRST_WORKER;
  assert(thread_id_of(local) == gettid());
#endif
  exercise();
  cancel_after_close();
  return arg;
}

int main(int argc, char **argv) {
  assert(argc == 2);
  int second = !strcmp(argv[1], "worker");
  struct sigaction action = {.sa_handler = handle};
  assert(!sigemptyset(&action.sa_mask));
  assert(!sigaction(SIGUSR1, &action, NULL));
  assert(!sigaction(SIGUSR2, &action, NULL));
  assert(!sem_init(&finish, 0, 0));
  pthread_t peer;
  assert(!pthread_create(&peer, NULL, worker, second ? &peer : NULL));
  if (!second) {
#ifdef __wasi__
    local = MAIN;
#endif
    exercise();
    assert(!sem_post(&finish));
  }
  void *status;
  assert(!pthread_join(peer, &status));
  if (second) {
    assert(status == PTHREAD_CANCELED && cleaned == 1);
    assert(close(BAD_FD) == -1 && errno == EBADF);
  }
  assert(!sem_destroy(&finish));
  puts("signal locks ok");
}
