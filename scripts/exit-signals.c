// The mask a main thread leaves behind when it calls pthread_exit, through
// libc's own __waffle_signal_block_exit.
//
// Wasmtime's wasi-threads mode cannot stub host imports, so this program
// stands in for the host and defines the runtime_proc signal imports libc
// links. Build it with one of:
// - WITH_SIGACTION: the program installs a handler and never sets a mask;
// - WITH_SIGMASK: a worker calls pthread_sigmask after main has exited;
// - WITH_SIGPROCMASK: the same through sigprocmask.
// It checks that main blocks its signals once, after its cleanup handlers and
// thread-specific data destructors and before a joiner sees it gone, with the
// exact operation and mask, and that a secondary thread's exit blocks nothing.
// With the argument "alone", main is the last thread and blocks nothing.
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wasi/waffle_signal_modes.h>

#define BLOCK_WITHOUT_DISPATCH (SIG_BLOCK | 0x100)
// Every signal but 32 to 34, which libc keeps for itself: bit n - 1 is signal n.
#define APPLICATION_SIGNALS 0xfffffffc7fffffffull

// pthread_exit defers signals only in a program that can catch one.
#ifdef WITH_SIGACTION
#define EXIT_DEFERRALS 1
#else
#define EXIT_DEFERRALS 0
#endif

static pthread_t initial;
static pthread_key_t key;
static int exit_blocks, worker_masks, deferrals, cleaned, destroyed;

static void fail(const char *what) {
  printf("FAIL: %s\n", what);
  fflush(stdout);
  _Exit(1);
}

static void expect(int condition, const char *what) {
  if (!condition) fail(what);
}

static int read_count(int *count) { return __atomic_load_n(count, __ATOMIC_SEQ_CST); }

static void check_exit_block(const uint64_t *set, const uint64_t *old) {
  expect(pthread_equal(pthread_self(), initial), "a secondary thread blocked its signals");
  expect(set && *set == APPLICATION_SIGNALS, "main blocked the wrong signals");
  expect(!old, "main asked for a mask nothing reads");
  expect(cleaned, "main blocked its signals before its cleanup handlers");
  expect(destroyed, "main blocked its signals before its destructors");
  expect(deferrals == EXIT_DEFERRALS, "main blocked its signals outside its deferral");
  __atomic_fetch_add(&exit_blocks, 1, __ATOMIC_SEQ_CST);
}

int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  if (how == BLOCK_WITHOUT_DISPATCH) {
    check_exit_block(set, old);
    return 0;
  }
  expect(!pthread_equal(pthread_self(), initial), "main changed its mask another way");
  expect(how == SIG_BLOCK, "a worker changed its mask another way");
  if (old) *old = 0;
  __atomic_fetch_add(&worker_masks, 1, __ATOMIC_SEQ_CST);
  return 0;
}

// Both also link abort(), which imports this.
int __waffle_runtime_signal(int signal, int mode) {
  (void)signal;
  if (!pthread_equal(pthread_self(), initial)) return 0;
  if (mode == RP_SIGNAL_CRITICAL_ENTER) deferrals++;
  if (mode == RP_SIGNAL_CRITICAL_EXIT || mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH) deferrals--;
  return 0;
}

#ifdef WITH_SIGACTION
int __waffle_runtime_claim_signal(void *info) {
  (void)info;
  return 0;
}

static void on_usr1(int signal) { (void)signal; }
#endif

static void cleanup(void *arg) {
  (void)arg;
  expect(!destroyed, "a destructor ran before a cleanup handler");
  cleaned = 1;
}

static void destroy(void *value) {
  (void)value;
  destroyed = 1;
}

static void use_signals(void) {
#ifndef WITH_SIGACTION
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGUSR1);
#ifdef WITH_SIGPROCMASK
  expect(!sigprocmask(SIG_BLOCK, &set, 0), "sigprocmask");
#else
  expect(!pthread_sigmask(SIG_BLOCK, &set, 0), "pthread_sigmask");
#endif
#endif
}

static void *returns(void *arg) { return arg; }

// Outlives main, then exits the process as the last thread.
static void *last(void *arg) {
  (void)arg;
  expect(!pthread_join(initial, 0), "join main");
  expect(read_count(&exit_blocks) == 1, "main was joined before it blocked its signals once");
  use_signals();
  pthread_t thread;
  expect(!pthread_create(&thread, 0, returns, 0) && !pthread_join(thread, 0), "join a worker");
  return 0;
}

static void report(void) {
  printf("%d%d\n", read_count(&exit_blocks), read_count(&worker_masks));
  fflush(stdout);
}

int main(int argc, char **argv) {
  initial = pthread_self();
  expect(!atexit(report), "atexit");
#ifdef WITH_SIGACTION
  struct sigaction action = {.sa_handler = on_usr1};
  expect(!sigaction(SIGUSR1, &action, 0), "sigaction");
#endif
  expect(!pthread_key_create(&key, destroy) && !pthread_setspecific(key, &key), "key");
  pthread_t thread;
  int alone = argc == 2 && !strcmp(argv[1], "alone");
  if (!alone) expect(!pthread_create(&thread, 0, last, 0), "create");
  pthread_cleanup_push(cleanup, 0);
  pthread_exit(0);
  pthread_cleanup_pop(0);
}
