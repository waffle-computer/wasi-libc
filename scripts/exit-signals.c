// The mask a main thread leaves behind when it calls pthread_exit, through
// libc's own __waffle_signal_block_exit, or __waffle_poll_block_exit for ppoll
// and pselect.
//
// Wasmtime's wasi-threads mode cannot stub host imports, so this program
// stands in for the host and defines the runtime_proc signal imports libc
// links. Build it with one of:
// - WITH_SIGACTION: the program installs a handler and never sets a mask;
// - WITH_SIGMASK: a worker calls pthread_sigmask after main has exited;
// - WITH_SIGPROCMASK: the same through sigprocmask;
// - WITH_SIGSUSPEND, WITH_EPOLL_PWAIT, WITH_EPOLL_PWAIT2, WITH_PPOLL or
//   WITH_PSELECT: the worker only waits under a temporary mask. The last two
//   link waffle-process.o.
// It checks that main blocks its signals once, after its cleanup handlers and
// thread-specific data destructors and before a joiner sees it gone, with the
// exact operation and mask, and that a secondary thread's exit blocks nothing.
// With the argument "alone", main is the last thread and blocks nothing.
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/select.h>
#include <wasi/api.h>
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

static void record_worker_mask(const uint64_t *mask) {
  expect(!pthread_equal(pthread_self(), initial), "main changed its mask another way");
  expect(mask && *mask == UINT64_C(1) << (SIGUSR1 - 1), "a worker set the wrong mask");
  __atomic_fetch_add(&worker_masks, 1, __ATOMIC_SEQ_CST);
}

int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  if (how == BLOCK_WITHOUT_DISPATCH) {
    check_exit_block(set, old);
    return 0;
  }
  expect(how == SIG_BLOCK, "a worker changed its mask another way");
  if (old) *old = 0;
  record_worker_mask(set);
  return 0;
}

// The waits under a temporary mask. Each returns as if a handler ran or nothing was ready.
int __waffle_runtime_sigsuspend(const uint64_t *mask, uint32_t mask_len) {
  expect(mask_len == sizeof *mask, "sigsuspend passed another mask size");
  record_worker_mask(mask);
  return -EINTR;
}

int32_t __waffle_rp_epoll_pwait(int32_t epfd, struct epoll_event *events, int32_t maxevents,
                                int64_t timeout_ns, const uint64_t *sigmask, int32_t *count) {
  (void)epfd, (void)events, (void)maxevents, (void)timeout_ns;
  record_worker_mask(sigmask);
  *count = 0;
  return 0;
}

int32_t __waffle_rp_ppoll(const __wasi_subscription_t *subscriptions, __wasi_event_t *events,
                          uint32_t nsubscriptions, __wasi_size_t *nevents,
                          const uint64_t *sigmask) {
  (void)subscriptions, (void)events, (void)nsubscriptions;
  record_worker_mask(sigmask);
  *nevents = 0;
  return 0;
}

// waffle-process.o announces a worker's exit through this.
int32_t __waffle_rp_thread_exit(void) { return 0; }

// These links also pull in abort(), which imports this.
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

#ifdef WITH_SIGACTION
static void use_mask(const sigset_t *set) { (void)set; }
#elif defined(WITH_SIGMASK)
static void use_mask(const sigset_t *set) {
  expect(!pthread_sigmask(SIG_BLOCK, set, 0), "pthread_sigmask");
}
#elif defined(WITH_SIGPROCMASK)
static void use_mask(const sigset_t *set) {
  expect(!sigprocmask(SIG_BLOCK, set, 0), "sigprocmask");
}
#elif defined(WITH_SIGSUSPEND)
static void use_mask(const sigset_t *set) {
  expect(sigsuspend(set) == -1 && errno == EINTR, "sigsuspend");
}
#elif defined(WITH_EPOLL_PWAIT)
static void use_mask(const sigset_t *set) {
  struct epoll_event event;
  expect(!epoll_pwait(0, &event, 1, -1, set), "epoll_pwait");
}
#elif defined(WITH_EPOLL_PWAIT2)
static void use_mask(const sigset_t *set) {
  struct epoll_event event;
  expect(!epoll_pwait2(0, &event, 1, 0, set), "epoll_pwait2");
}
#elif defined(WITH_PPOLL)
static void use_mask(const sigset_t *set) { expect(!ppoll(0, 0, 0, set), "ppoll"); }
#elif defined(WITH_PSELECT)
static void use_mask(const sigset_t *set) { expect(!pselect(0, 0, 0, 0, 0, set), "pselect"); }
#else
#error "name the call under test with one of the WITH_ macros"
#endif

static void use_signals(void) {
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGUSR1);
  use_mask(&set);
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
