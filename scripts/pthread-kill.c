// pthread_kill, raise on a secondary thread and the reserved signals 32 to 34.
//
// "reserved" runs on both targets: signal sets, sigaction and raise refuse
// 32 to 34 before reaching the host. On the threads target, -DRECORD_HOOKS
// defines the hooks waffle-process.o and sigaction provide, so a stock engine
// checks which thread number and signal reach runtime_proc.thread_kill and
// that the kill-lock section is signal-critical. Without them, "stock"
// checks that libc.a alone fails with ENOSYS.
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#ifdef _REENTRANT
#include <pthread.h>
#include <sched.h>
#endif

#define RESERVED_FIRST 32
#define RESERVED_LAST 34
#define FIRST_REALTIME 35
#define OUT_OF_RANGE 65
#define BAD_NUMBER (-1)
#define MAIN_LOCAL 1
#define EXIT_WAIT_TRIES 10000000

static void fail(const char *what) {
  printf("FAIL: %s\n", what);
  fflush(stdout);
  _Exit(1);
}

static void expect(int condition, const char *what) {
  if (!condition) fail(what);
}

static void reserved(void) {
  sigset_t set;
  sigfillset(&set);
  for (int sig = RESERVED_FIRST; sig <= RESERVED_LAST; ++sig) {
    expect(!sigismember(&set, sig), "sigfillset holds a reserved signal");
    errno = 0;
    expect(sigaddset(&set, sig) == -1 && errno == EINVAL, "sigaddset took a reserved signal");
    errno = 0;
    expect(sigdelset(&set, sig) == -1 && errno == EINVAL, "sigdelset took a reserved signal");
    errno = 0;
    expect(sigaction(sig, NULL, NULL) == -1 && errno == EINVAL,
           "sigaction took a reserved signal");
    errno = 0;
    expect(raise(sig) == -1 && errno == EINVAL, "raise took a reserved signal");
  }
  expect(sigismember(&set, FIRST_REALTIME) == 1, "sigfillset lacks SIGRTMIN");
  expect(sigaddset(&set, FIRST_REALTIME) == 0, "sigaddset refused SIGRTMIN");
  expect(SIGRTMIN == FIRST_REALTIME, "SIGRTMIN is not 35");
}

#ifdef _REENTRANT
static pthread_t initial;
static _Thread_local int deferred;
static int calls, last_local, last_signal, reply, locked_calls;
static int sibling_local;

#ifdef RECORD_HOOKS
void __waffle_signal_defer_enter(void) {
  if (deferred++) fail("nested defer");
}

int __waffle_signal_defer_exit(void) {
  if (--deferred) fail("unbalanced defer");
  return 0;
}

int __waffle_thread_kill_hook(int local, int sig) {
  ++calls;
  if (deferred == 1) ++locked_calls;
  last_local = local;
  last_signal = sig;
  return reply;
}
#endif

// A continuation fork child names its leader the image's main thread.
__attribute__((__visibility__("hidden"))) void __waffle_pthread_kill_atfork(pthread_t self);

static void reset(void) {
  calls = locked_calls = last_local = last_signal = reply = 0;
}

static void expect_sent(int local, int sig, const char *what) {
  if (calls != 1 || locked_calls != 1 || last_local != local || last_signal != sig) {
    printf("FAIL: %s: calls %d locked %d local %d signal %d\n", what, calls, locked_calls,
           last_local, last_signal);
    fflush(stdout);
    _Exit(1);
  }
}

static void *raise_on_self(void *arg) {
  (void)arg;
  reset();
  expect(raise(SIGUSR1) == 0, "raise on a secondary");
  sibling_local = last_local;
  expect(sibling_local != MAIN_LOCAL, "a secondary raised as the main thread");
  expect_sent(sibling_local, SIGUSR1, "raise on a secondary");

  reset();
  reply = -EAGAIN;
  errno = 0;
  expect(raise(SIGUSR2) == -1 && errno == EAGAIN, "raise lost the host error");

  reset();
  expect(pthread_kill(initial, 0) == 0, "pthread_kill to the main thread");
  expect_sent(MAIN_LOCAL, 0, "pthread_kill to the main thread");

  // After a fork from this thread, the child's leader is its main thread.
  __waffle_pthread_kill_atfork(pthread_self());
  reset();
  expect(pthread_kill(pthread_self(), SIGUSR1) == 0, "pthread_kill to a fork leader");
  expect_sent(MAIN_LOCAL, SIGUSR1, "pthread_kill to a fork leader");
  __waffle_pthread_kill_atfork(NULL);
  return NULL;
}

static void *idle(void *arg) { return arg; }

static void hooks(void) {
  initial = pthread_self();
  reset();
  expect(pthread_kill(initial, 0) == 0, "signal 0 to self");
  expect_sent(MAIN_LOCAL, 0, "signal 0 to self");

  pthread_t sibling;
  expect(pthread_create(&sibling, NULL, raise_on_self, NULL) == 0, "pthread_create");
  expect(pthread_join(sibling, NULL) == 0, "pthread_join");

  int invalid[] = {BAD_NUMBER, RESERVED_FIRST, RESERVED_FIRST + 1, RESERVED_LAST, OUT_OF_RANGE};
  for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
    reset();
    expect(pthread_kill(initial, invalid[i]) == EINVAL, "pthread_kill took an invalid signal");
    expect(calls == 0, "an invalid signal reached the host");
  }

  reset();
  reply = -ESRCH;
  expect(pthread_kill(initial, SIGUSR1) == ESRCH, "pthread_kill lost ESRCH");

  // An exited thread that is not yet joined reads as success, as in musl and
  // glibc, and the host is no longer asked once the thread has finished.
  pthread_t gone;
  expect(pthread_create(&gone, NULL, idle, NULL) == 0, "pthread_create");
  int status = -1;
  for (int tries = 0; tries < EXIT_WAIT_TRIES; ++tries) {
    reset();
    status = pthread_kill(gone, 0);
    if (!calls) break;
    sched_yield();
  }
  expect(status == 0 && calls == 0, "pthread_kill to an exited thread");
  expect(pthread_join(gone, NULL) == 0, "pthread_join");
}

static void stock(void) {
  pthread_t self = pthread_self();
  expect(pthread_kill(self, 0) == ENOSYS, "stock pthread_kill is not ENOSYS");
  expect(pthread_kill(self, RESERVED_LAST) == EINVAL, "stock pthread_kill took 34");
}
#endif

int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "";
  if (!strcmp(mode, "reserved")) {
    reserved();
#ifdef _REENTRANT
  } else if (!strcmp(mode, "stock")) {
    stock();
#ifdef RECORD_HOOKS
  } else if (!strcmp(mode, "hooks")) {
    hooks();
#endif
#endif
  } else {
    fail("unknown mode");
  }
  printf("pthread_kill %s ok\n", mode);
  return 0;
}
