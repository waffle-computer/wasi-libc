// The thread exit announcement. A secondary thread calls
// runtime_proc.thread_exit, through waffle-process.o's
// __waffle_thread_exit_hook, after it takes the thread list lock and before a
// joiner can return. With -DRECORD_HOOKS the program defines the hook itself,
// answers an error the exit must ignore, and checks that:
// - a joined thread announces once, on itself, before pthread_join returns;
// - a detached thread announces;
// - neither the main thread's pthread_exit nor the last thread's exit
//   announces;
// - main's pthread_exit blocks its signals once, through
//   __waffle_signal_block_exit, after its cleanup handlers and before a joiner
//   returns, and no other thread's exit does;
// - with the argument "alone", main is the last thread and blocks nothing.
// Wasmtime's wasi-threads mode cannot stub host imports, so the run guest
// imports nothing from runtime_proc. Without RECORD_HOOKS the program only
// creates and joins a thread, for the link checks.
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void *returns(void *arg) { return arg; }

#ifdef RECORD_HOOKS
// Long enough that a joiner woken before the hook returns would see the old
// count.
#define HOOK_DELAY_NS 20000000
#define POLL_NS 1000000
#define WAIT_TRIES 10000
#define JOINED_ONLY 1
#define JOINED_AND_DETACHED 2

static int announced;
static pthread_t last_caller;
static pthread_t initial;
static int blocked;

static void fail(const char *what) {
  printf("FAIL: %s (announced %d)\n", what, __atomic_load_n(&announced, __ATOMIC_SEQ_CST));
  fflush(stdout);
  _Exit(1);
}

int __waffle_thread_exit_hook(void) {
  struct timespec delay = {0, HOOK_DELAY_NS};
  nanosleep(&delay, 0);
  last_caller = pthread_self();
  __atomic_fetch_add(&announced, 1, __ATOMIC_SEQ_CST);
  return -ENOSYS;
}

void __waffle_signal_block_exit(void) {
  struct timespec delay = {0, HOOK_DELAY_NS};
  nanosleep(&delay, 0);
  if (!pthread_equal(pthread_self(), initial)) fail("a secondary thread blocked its signals");
  __atomic_fetch_add(&blocked, 1, __ATOMIC_SEQ_CST);
}

static int blocks(void) { return __atomic_load_n(&blocked, __ATOMIC_SEQ_CST); }

static void cleanup(void *arg) {
  (void)arg;
  if (blocks()) fail("main blocked its signals before its cleanup handlers");
  printf("C");
}

static void joined(void) {
  pthread_t thread;
  void *result;
  if (pthread_create(&thread, 0, returns, &thread)) fail("create");
  if (pthread_join(thread, &result) || result != &thread) fail("join");
  if (__atomic_load_n(&announced, __ATOMIC_SEQ_CST) != JOINED_ONLY)
    fail("pthread_join returned before the thread announced");
  if (!pthread_equal(last_caller, thread)) fail("announced on another thread");
  printf("J");
}

static void detached(void) {
  pthread_attr_t attr;
  pthread_t thread;
  struct timespec poll = {0, POLL_NS};
  if (pthread_attr_init(&attr) || pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED))
    fail("attr");
  if (pthread_create(&thread, &attr, returns, 0)) fail("create detached");
  for (int i = 0; __atomic_load_n(&announced, __ATOMIC_SEQ_CST) != JOINED_AND_DETACHED; i++) {
    if (i == WAIT_TRIES) fail("a detached thread did not announce");
    nanosleep(&poll, 0);
  }
  printf("D");
}

static void report(void) {
  printf("%d%d\n", __atomic_load_n(&announced, __ATOMIC_SEQ_CST), blocks());
  fflush(stdout);
}

// Outlives the main thread, then exits the process as the last thread.
static void *last(void *arg) {
  (void)arg;
  if (pthread_join(initial, 0)) fail("join main");
  if (blocks() != 1) fail("main was joined before it blocked its signals once");
  return 0;
}

int main(int argc, char **argv) {
  pthread_t thread;
  initial = pthread_self();
  if (atexit(report)) fail("atexit");
  if (argc == 2 && !strcmp(argv[1], "alone")) pthread_exit(0);
  joined();
  detached();
  if (pthread_create(&thread, 0, last, 0)) fail("create last");
  pthread_cleanup_push(cleanup, 0);
  pthread_exit(0);
  pthread_cleanup_pop(0);
}
#else
int main(void) {
  pthread_t thread;
  void *result;
  return pthread_create(&thread, 0, returns, &thread) || pthread_join(thread, &result) ||
         result != &thread;
}
#endif
