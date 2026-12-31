// pthread_kill, raise on a secondary thread and the reserved signals 32 to 34.
//
// "reserved" runs on both targets: signal sets refuse and never hold 32 to
// 34. On wasm32-wasip1 sigaction and raise also refuse them before reaching
// the host, an action's recorded sa_mask never holds them, and raise(0) succeeds. On the threads
// target "stock" checks that libc.a alone fails with ENOSYS, and with
// -DRECORD_HOOKS, which defines the hooks waffle-process.o and sigaction
// provide, "hooks" checks which thread number and signal reach
// runtime_proc.thread_kill and that the kill-lock section is signal-critical.
// Wasmtime's wasi-threads mode cannot stub host imports, so the threads guests
// import nothing from runtime_proc.
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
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
#define RAISE_MAIN_THREAD (-1)
#define EXIT_WAIT_TRIES 10000000

static void fail(const char *what) {
  printf("FAIL: %s\n", what);
  fflush(stdout);
  _Exit(1);
}

static void expect(int condition, const char *what) {
  if (!condition) fail(what);
}

#ifndef _REENTRANT
// Stands in for runtime_proc.signal, which stock Wasmtime does not provide:
// every request succeeds, so sigaction records the action it is given.
int __waffle_runtime_signal(int signal, int mode) {
  (void)signal;
  (void)mode;
  return 0;
}

static void ignore_signal(int sig) { (void)sig; }

// An action installed with every sa_mask bit set reads back without 32 to 34.
static void reserved_action_mask(void) {
  struct sigaction action, old;
  memset(&action, 0, sizeof action);
  memset(&action.sa_mask, 0xff, sizeof action.sa_mask);
  action.sa_handler = ignore_signal;
  expect(sigaction(SIGUSR1, &action, NULL) == 0, "sigaction refused a full sa_mask");
  expect(sigaction(SIGUSR1, NULL, &old) == 0, "sigaction query failed");
  for (int sig = RESERVED_FIRST; sig <= RESERVED_LAST; ++sig)
    expect(!sigismember(&old.sa_mask, sig), "sigaction returned a reserved signal in sa_mask");
  expect(sigismember(&old.sa_mask, FIRST_REALTIME) == 1, "sigaction dropped SIGRTMIN from sa_mask");
}

static void reserved_calls(int sig) {
  errno = 0;
  expect(sigaction(sig, NULL, NULL) == -1 && errno == EINVAL,
         "sigaction took a reserved signal");
  errno = 0;
  expect(raise(sig) == -1 && errno == EINVAL, "raise took a reserved signal");
}
#endif

static void reserved(void) {
  sigset_t set;
  sigfillset(&set);
  for (int sig = RESERVED_FIRST; sig <= RESERVED_LAST; ++sig) {
    expect(!sigismember(&set, sig), "sigfillset holds a reserved signal");
    errno = 0;
    expect(sigaddset(&set, sig) == -1 && errno == EINVAL, "sigaddset took a reserved signal");
    errno = 0;
    expect(sigdelset(&set, sig) == -1 && errno == EINVAL, "sigdelset took a reserved signal");
#ifndef _REENTRANT
    reserved_calls(sig);
#endif
  }
  expect(sigismember(&set, FIRST_REALTIME) == 1, "sigfillset lacks SIGRTMIN");
  expect(sigaddset(&set, FIRST_REALTIME) == 0, "sigaddset refused SIGRTMIN");
  expect(SIGRTMIN == FIRST_REALTIME, "SIGRTMIN is not 35");
#ifndef _REENTRANT
  reserved_action_mask();
  expect(raise(0) == 0, "raise refused the null signal");
#endif
}

#ifdef RECORD_HOOKS
static pthread_t initial;
static _Thread_local int deferred;
static int calls, last_local, last_signal, reply, locked_calls;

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

// raise sends through this after checking the signal. A continuation fork
// child names its leader the image's main thread.
__attribute__((__visibility__("hidden"))) int __waffle_raise_on_thread(int sig);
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

static void *idle(void *arg) { return arg; }

static void *secondary(void *arg) {
  (void)arg;
  reset();
  expect(__waffle_raise_on_thread(SIGUSR1) == 0, "raise on a secondary");
  int local = last_local;
  expect(local != MAIN_LOCAL, "a secondary raised as the main thread");
  expect_sent(local, SIGUSR1, "raise on a secondary");

  reset();
  expect(pthread_kill(pthread_self(), SIGUSR2) == 0, "pthread_kill to self");
  expect_sent(local, SIGUSR2, "pthread_kill to self");

  reset();
  reply = -EAGAIN;
  expect(__waffle_raise_on_thread(SIGUSR2) == EAGAIN, "raise lost the host error");

  reset();
  expect(pthread_kill(initial, 0) == 0, "pthread_kill to the main thread");
  expect_sent(MAIN_LOCAL, 0, "pthread_kill to the main thread");

  // After a fork from this thread, the child's leader is its main thread.
  __waffle_pthread_kill_atfork(pthread_self());
  reset();
  expect(pthread_kill(pthread_self(), SIGUSR1) == 0, "pthread_kill to a fork leader");
  expect_sent(MAIN_LOCAL, SIGUSR1, "pthread_kill to a fork leader");
  reset();
  expect(__waffle_raise_on_thread(SIGUSR1) == RAISE_MAIN_THREAD && calls == 0,
         "a fork leader raised as a secondary");
  __waffle_pthread_kill_atfork(NULL);
  return NULL;
}

static void hooks(void) {
  initial = pthread_self();
  reset();
  expect(pthread_kill(initial, 0) == 0, "signal 0 to self");
  expect_sent(MAIN_LOCAL, 0, "signal 0 to self");
  reset();
  expect(__waffle_raise_on_thread(SIGUSR1) == RAISE_MAIN_THREAD && calls == 0,
         "the main thread raised as a secondary");

  // Waffle numbers spawned threads from 2, keeping 1 for the main thread.
  // Wasmtime numbers them from 1, so use up that number first.
  pthread_t sibling;
  expect(pthread_create(&sibling, NULL, idle, NULL) == 0, "pthread_create");
  expect(pthread_join(sibling, NULL) == 0, "pthread_join");
  expect(pthread_create(&sibling, NULL, secondary, NULL) == 0, "pthread_create");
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
#elif defined(_REENTRANT)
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
#ifdef RECORD_HOOKS
  } else if (!strcmp(mode, "hooks")) {
    hooks();
#elif defined(_REENTRANT)
  } else if (!strcmp(mode, "stock")) {
    stock();
#endif
  } else {
    fail("unknown mode");
  }
  printf("pthread_kill %s ok\n", mode);
  return 0;
}
