// Deferred pthread_cancel on wasm32-wasip1-threads, run under Wasmtime.
//
// Wasmtime cannot deliver SIGCANCEL, so this program stands in for the host:
// it defines the runtime_proc signal imports libc links with cancellation,
// the thread_kill hook waffle-process.o provides, and preview 1's fd_read. Its
// fd_read blocks like a pipe read and behaves as Waffle's restart loop does:
// pending signals run libc's exported dispatcher until none is left, the first
// handler that ran decides whether the read restarts, a cancel that can act
// ends it with EINTR whatever ran first, and "no handler" keeps waiting.
//
// "cancel" checks the points' rules: a pending cancel acts at the entry test
// without reaching the host, SIGCANCEL interrupts a blocked read, a disabled
// or masked cancel does not, a committed result is returned, handlers run in
// LIFO order and pthread_join reads PTHREAD_CANCELED. It also checks the
// futex points, the dispatcher's answers and the continuation fork reset, and
// that every canceled thread has announced its exit when its join returns.
// It also checks that the opens and closes libc makes inside tmpfile, mknod,
// truncate, opendir, closedir and scandir never act on a request, and that an
// empty writev does. It needs /tmp.
//
// "unsent", built with CANCEL_WITHOUT_THREAD_KILL as a link without
// waffle-process.o, checks that canceling another thread fails with ENOSYS
// and changes nothing.
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#define SIGCANCEL_NUMBER 34
#define RP_SIGNAL_HANDLE 2
#define RP_DISPATCH_NONE 0
#define RP_DISPATCH_RAN 1
#define RP_DISPATCH_SA_RESTART 2
#define RP_DISPATCH_NO_RESTART 4
#define WASI_ERRNO_SUCCESS 0
#define WASI_ERRNO_INTR 27
#define WAIT_FOREVER (-1)
#define HANDLER_COUNT 3
#define SEM_SLICE_NS 10000000L
#define NSEC_PER_SEC 1000000000L
#define EXIT_POLL_NS 1000000L
#define EXIT_POLL_TRIES 10000
// Long enough that a joiner woken before the announcement returns would see
// it missing.
#define ANNOUNCE_DELAY_NS 20000000L
#define BYTE 'x'
#define KEEP_WAITING (-1)
#define NODE_PATH "/tmp/pthread-cancel-node"
#define NODE_MODE 0600

enum read_mode { READ_DISPATCH, READ_COMMIT_FIRST };

static void fail(const char *what) {
  printf("FAIL: %s\n", what);
  fflush(stdout);
  _Exit(1);
}

static void expect(int condition, const char *what) {
  if (!condition) fail(what);
}

// The simulated host. `state` changes on every event a blocked call waits
// for, and wakes it.
static uint64_t pending;
static int state;
static int blocked;
static int data_ready;
static int host_reads;
static int installs;
static int sends;
static enum read_mode mode;

static void bump(void) {
  __atomic_add_fetch(&state, 1, __ATOMIC_SEQ_CST);
  __builtin_wasm_memory_atomic_notify(&state, (unsigned)-1);
}

static void wait_for(int *flag) {
  for (;;) {
    int seen = __atomic_load_n(&state, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(flag, __ATOMIC_SEQ_CST)) return;
    __builtin_wasm_memory_atomic_wait32(&state, seen, WAIT_FOREVER);
  }
}

static void set_flag(int *flag, int value) {
  __atomic_store_n(flag, value, __ATOMIC_SEQ_CST);
  bump();
}

static void reset_host(void) {
  __atomic_store_n(&pending, 0, __ATOMIC_SEQ_CST);
  blocked = data_ready = host_reads = 0;
  mode = READ_DISPATCH;
}

int __waffle_runtime_signal(int sig, int how) {
  if (sig == SIGCANCEL_NUMBER && how == RP_SIGNAL_HANDLE) ++installs;
  return 0;
}

int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  (void)how;
  (void)set;
  if (old) *old = 0;
  return 0;
}

// Claims the lowest pending signal, as Linux delivers standard signals.
int __waffle_runtime_claim_signal(void *info) {
  (void)info;
  for (;;) {
    uint64_t bits = __atomic_load_n(&pending, __ATOMIC_SEQ_CST);
    if (!bits) return 0;
    uint64_t lowest = bits & -bits;
    if (__atomic_compare_exchange_n(&pending, &bits, bits & ~lowest, 0, __ATOMIC_SEQ_CST,
                                    __ATOMIC_SEQ_CST))
      return __builtin_ctzll(lowest) + 1;
  }
}

static void post_signal(int sig) {
  __atomic_or_fetch(&pending, UINT64_C(1) << (sig - 1), __ATOMIC_SEQ_CST);
}

#ifndef CANCEL_WITHOUT_THREAD_KILL
int __waffle_thread_kill_hook(int local, int sig) {
  (void)local;
  if (sig == SIGCANCEL_NUMBER) ++sends;
  if (sig) post_signal(sig);
  bump();
  return 0;
}
#endif

extern int32_t __waffle_signal_dispatch(void);

static int announced;
static pthread_t announcer;

// The exit announcement waffle-process.o makes over runtime_proc.thread_exit,
// which frees the thread's place in the kernel's thread limits. A canceled
// thread still carries its request here, so the sleep, itself a point, also
// checks that the exit path cannot be canceled.
int __waffle_thread_exit_hook(void) {
  struct timespec delay = {0, ANNOUNCE_DELAY_NS};
  nanosleep(&delay, NULL);
  announcer = pthread_self();
  __atomic_add_fetch(&announced, 1, __ATOMIC_SEQ_CST);
  return 0;
}

static int32_t deliver(int32_t iovs, int32_t nread) {
  struct iovec *iov = (struct iovec *)iovs;
  *(char *)iov[0].iov_base = BYTE;
  *(size_t *)nread = 1;
  __atomic_store_n(&data_ready, 0, __ATOMIC_SEQ_CST);
  return WASI_ERRNO_SUCCESS;
}

// A blocked read's answer to a pending signal, or KEEP_WAITING when none is
// pending or the dispatcher restarts the read. READ_COMMIT_FIRST delivers the
// byte before the signal is dispatched.
static int32_t read_signaled(int32_t iovs, int32_t nread) {
  if (!__atomic_load_n(&pending, __ATOMIC_SEQ_CST)) return KEEP_WAITING;
  if (mode == READ_COMMIT_FIRST) return deliver(iovs, nread);
  int handlers = 0, restart = 0, interrupt = 0;
  while (__atomic_load_n(&pending, __ATOMIC_SEQ_CST)) {
    int32_t result = __waffle_signal_dispatch();
    if (!(result & RP_DISPATCH_RAN)) continue;
    if (!handlers++) restart = (result & RP_DISPATCH_SA_RESTART) != 0;
    if (result & RP_DISPATCH_NO_RESTART) interrupt = 1;
  }
  return handlers && (interrupt || !restart) ? WASI_ERRNO_INTR : KEEP_WAITING;
}

// A pipe read that blocks until data arrives or a handler interrupts it.
int32_t __imported_wasi_snapshot_preview1_fd_read(int32_t fd, int32_t iovs, int32_t iovs_len,
                                                  int32_t nread) {
  (void)fd;
  (void)iovs_len;
  __atomic_add_fetch(&host_reads, 1, __ATOMIC_SEQ_CST);
  for (;;) {
    int seen = __atomic_load_n(&state, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&data_ready, __ATOMIC_SEQ_CST)) return deliver(iovs, nread);
    int32_t result = read_signaled(iovs, nread);
    if (result != KEEP_WAITING) return result;
    // Announcing the block changes `state`, so look again before waiting.
    if (!__atomic_load_n(&blocked, __ATOMIC_SEQ_CST)) {
      set_flag(&blocked, 1);
      continue;
    }
    __builtin_wasm_memory_atomic_wait32(&state, seen, WAIT_FOREVER);
  }
}

// Hidden libc functions this test drives directly.
__attribute__((__visibility__("hidden"))) int __waffle_cancel_mark(int marker);
__attribute__((__visibility__("hidden"))) int __waffle_cancel_requested(void);
__attribute__((__visibility__("hidden"))) void __waffle_tl_atfork(int who);

static int order[HANDLER_COUNT];
static int ran;

static void record(void *arg) { order[ran++] = (int)(intptr_t)arg; }

static void expect_lifo(void) {
  expect(ran == HANDLER_COUNT, "cleanup handlers did not all run");
  for (int i = 0; i < HANDLER_COUNT; ++i)
    expect(order[i] == HANDLER_COUNT - i, "cleanup handlers ran out of LIFO order");
}

static char byte;

static void *blocked_read(void *arg) {
  (void)arg;
  pthread_cleanup_push(record, (void *)1);
  pthread_cleanup_push(record, (void *)2);
  pthread_cleanup_push(record, (void *)3);
  (void)read(0, &byte, 1);
  pthread_cleanup_pop(0);
  pthread_cleanup_pop(0);
  pthread_cleanup_pop(0);
  return NULL;
}

static void *disabled_read(void *arg) {
  (void)arg;
  pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
  if (read(0, &byte, 1) != 1) fail("a disabled read did not complete");
  pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
  pthread_testcancel();
  fail("pthread_testcancel did not act");
  return NULL;
}

static int canceled;

// The cancel is pending before read: the entry test acts and the host never
// sees the read.
static void *entry_read(void *arg) {
  (void)arg;
  pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
  wait_for(&canceled);
  pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
  (void)read(0, &byte, 1);
  fail("read with a pending cancel returned");
  return NULL;
}

static void *masked_read(void *arg) {
  (void)arg;
  pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
  wait_for(&canceled);
  pthread_setcancelstate(PTHREAD_CANCEL_MASKED, NULL);
  errno = 0;
  if (read(0, &byte, 1) != -1 || errno != ECANCELED) fail("a masked read did not fail ECANCELED");
  int state_after = -1;
  pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &state_after);
  expect(state_after == PTHREAD_CANCEL_DISABLE, "ECANCELED left cancellation enabled");
  return (void *)&byte;
}

// The read commits before the signal is dispatched. Outside any point the
// dispatcher answers SIGCANCEL with "no handler".
static void *committed_read(void *arg) {
  (void)arg;
  if (read(0, &byte, 1) != 1) fail("a committed read was canceled");
  expect(__waffle_signal_dispatch() == RP_DISPATCH_NONE, "SIGCANCEL outside a point ran");
  pthread_testcancel();
  fail("pthread_testcancel did not act after a committed read");
  return NULL;
}

static int handler_marker = -1;

static void on_usr1(int sig) {
  (void)sig;
  pthread_cancel(pthread_self());
  handler_marker = __waffle_cancel_requested();
}

static int nested_result = -1;
static int nested_left;

// Restarting handler that raises the next signal, which it masks no further.
static void on_usr1_raise(int sig) {
  (void)sig;
  pthread_kill(pthread_self(), SIGUSR2);
}

// The cancel comes during the second handler, which also claims SIGCANCEL
// itself, as a checkpoint inside it would: the claim has no effect there.
// Canceling yourself sends no signal, so the handler posts it.
static void on_usr2_cancel(int sig) {
  (void)sig;
  pthread_cancel(pthread_self());
  post_signal(SIGCANCEL_NUMBER);
  nested_result = __waffle_signal_dispatch();
  nested_left = __atomic_load_n(&pending, __ATOMIC_SEQ_CST) != 0;
}

static int cancel_answer;

// SIGCANCEL claimed inside a point with a request pending, as when the cancel
// comes after the last handler returned.
static void *answering(void *arg) {
  (void)arg;
  expect(pthread_cancel(pthread_self()) == 0, "self-cancel");
  post_signal(SIGCANCEL_NUMBER);
  int outer = __waffle_cancel_mark(1);
  cancel_answer = __waffle_signal_dispatch();
  __waffle_cancel_mark(outer);
  pthread_testcancel();
  fail("pthread_testcancel did not act after SIGCANCEL's answer");
  return NULL;
}

// A handler with SA_RESTART interrupts the read when it leaves a cancel
// pending.
static void *handler_read(void *arg) {
  (void)arg;
  (void)read(0, &byte, 1);
  fail("SA_RESTART restarted a read with a cancel pending");
  return NULL;
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static int held;

static void observe_lock(void *arg) {
  (void)arg;
  held = pthread_mutex_trylock(&lock) == EBUSY;
  pthread_mutex_unlock(&lock);
}

static void *cond_waiter(void *arg) {
  (void)arg;
  pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
  wait_for(&canceled);
  pthread_mutex_lock(&lock);
  pthread_cleanup_push(observe_lock, NULL);
  pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
  for (;;) pthread_cond_wait(&cond, &lock);
  pthread_cleanup_pop(0);
  return NULL;
}

static sem_t sem;
static int waiting;

static struct timespec deadline_after(long ns) {
  struct timespec at;
  clock_gettime(CLOCK_REALTIME, &at);
  at.tv_nsec += ns;
  if (at.tv_nsec >= NSEC_PER_SEC) {
    at.tv_nsec -= NSEC_PER_SEC;
    ++at.tv_sec;
  }
  return at;
}

// Wasmtime does not interrupt a futex wait, so the cancel acts when a wait
// starts or ends. Every timed wait is a point, and short ones keep the thread
// waiting until the cancel lands, whenever it is sent.
static void *sem_waiter(void *arg) {
  (void)arg;
  set_flag(&waiting, 1);
  for (;;) {
    struct timespec at = deadline_after(SEM_SLICE_NS);
    if (sem_timedwait(&sem, &at) == 0 || errno != ETIMEDOUT) break;
  }
  fail("sem_timedwait with a cancel did not act");
  return NULL;
}

int __wasilibc_futex_wait_atomic_wait(volatile void *, int, int64_t, volatile int *);
int __wasilibc_futex_wait_maybe_busy(volatile void *, int, int64_t, volatile int *);

static _Thread_local int cancels_in_wait;
static int wait_answer;
static int marker_after = -1;

// libc calls this for every futex wait. For one thread it stands in for a host
// whose wait a cancel interrupts: it asks the dispatcher, and only the answer
// "ran, no restart" ends the wait.
int __wasilibc_futex_wait_maybe_busy(volatile void *addr, int val, int64_t max_wait_ns,
                                     volatile int *cancel) {
  if (!cancels_in_wait) return __wasilibc_futex_wait_atomic_wait(addr, val, max_wait_ns, cancel);
  expect(pthread_cancel(pthread_self()) == 0, "self-cancel");
  post_signal(SIGCANCEL_NUMBER);
  wait_answer = __waffle_signal_dispatch();
  return 0;
}

static void observe_marker(void *arg) {
  (void)arg;
  marker_after = __waffle_cancel_mark(0);
}

static void *interrupted_sem_waiter(void *arg) {
  (void)arg;
  pthread_cleanup_push(observe_marker, NULL);
  cancels_in_wait = 1;
  (void)sem_wait(&sem);
  pthread_cleanup_pop(0);
  fail("sem_wait returned after a cancel interrupted it");
  return NULL;
}

static void *async_self(void *arg) {
  (void)arg;
  pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);
  pthread_cancel(pthread_self());
  fail("asynchronous self-cancel returned");
  return NULL;
}

static void *idle(void *arg) { return arg; }

static int helpers_done;

// tmpfile, mknod, truncate, opendir, closedir and scandir are not points, so
// their own opens and closes finish under a pending cancel, and the next point
// acts.
static void *helpers(void *arg) {
  (void)arg;
  expect(pthread_cancel(pthread_self()) == 0, "self-cancel");
  FILE *file = tmpfile();
  expect(file != NULL, "tmpfile failed under a pending cancel");
  expect(fclose(file) == 0, "fclose failed under a pending cancel");
  expect(mknod(NODE_PATH, S_IFREG | NODE_MODE, 0) == 0, "mknod failed under a pending cancel");
  expect(truncate(NODE_PATH, 1) == 0, "truncate failed under a pending cancel");
  expect(unlink(NODE_PATH) == 0, "unlink");
  DIR *dir = opendir("/tmp");
  expect(dir != NULL, "opendir failed under a pending cancel");
  expect(closedir(dir) == 0, "closedir failed under a pending cancel");
  struct dirent **names = NULL;
  int count = scandir("/tmp", &names, NULL, NULL);
  expect(count >= 0, "scandir failed under a pending cancel");
  while (count > 0) free(names[--count]);
  free(names);
  helpers_done = 1;
  pthread_testcancel();
  fail("pthread_testcancel did not act after the helpers");
  return NULL;
}

// An empty writev is a point, as write(fd, "", 0) is.
static void *empty_writev(void *arg) {
  (void)arg;
  struct iovec none = {&byte, 0};
  expect(pthread_cancel(pthread_self()) == 0, "self-cancel");
  (void)writev(1, &none, 1);
  fail("an empty writev with a pending cancel returned");
  return NULL;
}

static void *unsent_target(void *arg) {
  (void)arg;
  wait_for(&canceled);
  pthread_testcancel();
  return &byte;
}

static void expect_canceled(pthread_t thread, const char *what) {
  void *result = NULL;
  expect(pthread_join(thread, &result) == 0, "pthread_join");
  expect(result == PTHREAD_CANCELED, what);
  expect(__atomic_load_n(&announced, __ATOMIC_SEQ_CST) == 1 && pthread_equal(announcer, thread),
         "pthread_join returned before the canceled thread announced its exit");
}

static pthread_t start(void *(*fn)(void *)) {
  reset_host();
  canceled = 0;
  waiting = 0;
  __atomic_store_n(&announced, 0, __ATOMIC_SEQ_CST);
  pthread_t thread;
  expect(pthread_create(&thread, NULL, fn, NULL) == 0, "pthread_create");
  return thread;
}

static void cancel_after_block(pthread_t thread) {
  wait_for(&blocked);
  expect(pthread_cancel(thread) == 0, "pthread_cancel");
}

static void cancel_pending(pthread_t thread) {
  expect(pthread_cancel(thread) == 0, "pthread_cancel");
  set_flag(&canceled, 1);
}

static void interrupted_read(void) {
  ran = 0;
  pthread_t thread = start(blocked_read);
  cancel_after_block(thread);
  expect_canceled(thread, "a canceled read did not exit PTHREAD_CANCELED");
  expect_lifo();
  expect(installs == 1 && sends == 1, "SIGCANCEL was not installed and sent once");
}

static void entry_test(void) {
  pthread_t thread = start(entry_read);
  set_flag(&data_ready, 1);
  cancel_pending(thread);
  expect_canceled(thread, "the entry test did not act");
  expect(host_reads == 0 && data_ready, "the entry test let the read reach the host");
}

static void disabled(void) {
  pthread_t thread = start(disabled_read);
  cancel_after_block(thread);
  set_flag(&data_ready, 1);
  expect_canceled(thread, "a disabled read was canceled");
}

static void masked(void) {
  pthread_t thread = start(masked_read);
  cancel_pending(thread);
  void *result = NULL;
  expect(pthread_join(thread, &result) == 0 && result == &byte, "a masked read exited");
}

static void committed(void) {
  pthread_t thread = start(committed_read);
  wait_for(&blocked);
  mode = READ_COMMIT_FIRST;
  expect(pthread_cancel(thread) == 0, "pthread_cancel");
  expect_canceled(thread, "a committed read did not cancel later");
}

static void handler(void) {
  struct sigaction action;
  memset(&action, 0, sizeof action);
  action.sa_handler = on_usr1;
  action.sa_flags = SA_RESTART;
  expect(sigaction(SIGUSR1, &action, NULL) == 0, "sigaction");
  pthread_t thread = start(handler_read);
  wait_for(&blocked);
  expect(pthread_kill(thread, SIGUSR1) == 0, "pthread_kill");
  expect_canceled(thread, "a handler's cancel did not interrupt the read");
  expect(handler_marker == 0, "a handler ran inside its point's marker");
}

// The first handler restarts the read, but a cancel that came during the
// second ends it: the second handler's answer says so, though SIGCANCEL itself
// was consumed while it ran.
static void later_handler(void) {
  struct sigaction action;
  memset(&action, 0, sizeof action);
  action.sa_handler = on_usr1_raise;
  action.sa_flags = SA_RESTART;
  expect(sigaction(SIGUSR1, &action, NULL) == 0, "sigaction");
  action.sa_handler = on_usr2_cancel;
  expect(sigaction(SIGUSR2, &action, NULL) == 0, "sigaction");
  pthread_t thread = start(handler_read);
  wait_for(&blocked);
  expect(pthread_kill(thread, SIGUSR1) == 0, "pthread_kill");
  expect_canceled(thread, "a cancel during a later handler did not interrupt the read");
  expect(nested_result == RP_DISPATCH_NONE, "SIGCANCEL inside a handler acted");
  expect(!nested_left, "the handler did not claim SIGCANCEL");
}

static void own_answer(void) {
  expect_canceled(start(answering), "a request left after SIGCANCEL's answer did not act");
  expect(cancel_answer == (RP_DISPATCH_RAN | RP_DISPATCH_NO_RESTART),
         "SIGCANCEL's own answer let an earlier handler restart the call");
}

static void futex_points(void) {
  held = 0;
  pthread_t thread = start(cond_waiter);
  cancel_pending(thread);
  expect_canceled(thread, "pthread_cond_wait did not act");
  expect(held, "pthread_cond_wait acted without its mutex");

  expect(sem_init(&sem, 0, 0) == 0, "sem_init");
  thread = start(sem_waiter);
  wait_for(&waiting);
  expect(pthread_cancel(thread) == 0, "pthread_cancel");
  expect_canceled(thread, "sem_timedwait did not act");

  expect_canceled(start(interrupted_sem_waiter), "sem_wait did not act");
  expect(wait_answer == (RP_DISPATCH_RAN | RP_DISPATCH_NO_RESTART),
         "SIGCANCEL did not end a futex wait");
  expect(marker_after == 0, "a futex wait left its marker set");
}

// True when canceling `thread` sent SIGCANCEL, that is while it still runs.
static int cancel_sends(pthread_t thread) {
  int before = sends;
  expect(pthread_cancel(thread) == 0, "pthread_cancel");
  return sends != before;
}

static void self_and_exited(void) {
  expect_canceled(start(async_self), "asynchronous self-cancel did not exit");

  // An exited thread that is not yet joined takes the cancel and sends
  // nothing.
  pthread_t gone = start(idle);
  struct timespec interval = {0, EXIT_POLL_NS};
  for (int tries = 0; tries < EXIT_POLL_TRIES && cancel_sends(gone); ++tries)
    nanosleep(&interval, NULL);
  expect(!cancel_sends(gone), "cancel after exit reached the host");
  expect(pthread_join(gone, NULL) == 0, "pthread_join");
}

static void internal_calls(void) {
  helpers_done = 0;
  expect_canceled(start(helpers), "the helpers' thread did not cancel");
  expect(helpers_done, "a helper acted on a pending cancel");
  expect_canceled(start(empty_writev), "an empty writev did not act");
}

// Without waffle-process.o, canceling another thread fails before it marks the
// thread or installs SIGCANCEL.
static void unsent(void) {
  pthread_t thread = start(unsent_target);
  expect(pthread_cancel(thread) == ENOSYS, "canceling without thread_kill did not fail ENOSYS");
  set_flag(&canceled, 1);
  void *result = NULL;
  expect(pthread_join(thread, &result) == 0, "pthread_join");
  expect(result == &byte, "a refused cancel canceled its target");
  expect(installs == 0, "a refused cancel installed SIGCANCEL");
}

// A continuation fork child's leader clears the request and the marker.
static void fork_reset(void) {
  pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
  expect(pthread_cancel(pthread_self()) == 0, "self-cancel");
  __waffle_cancel_mark(1);
  __waffle_tl_atfork(-1);
  __waffle_tl_atfork(1);
  expect(__waffle_cancel_mark(0) == 0, "the fork reset kept the marker");
  pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
  pthread_testcancel();
}

int main(int argc, char **argv) {
  if (argc == 2 && !strcmp(argv[1], "unsent")) {
    unsent();
    printf("pthread_cancel unsent ok\n");
    return 0;
  }
  if (argc < 2 || strcmp(argv[1], "cancel")) fail("unknown mode");
  interrupted_read();
  entry_test();
  disabled();
  masked();
  committed();
  handler();
  later_handler();
  own_answer();
  futex_points();
  self_and_exited();
  internal_calls();
  expect(installs == 1, "SIGCANCEL was installed more than once");
  fork_reset();
  printf("pthread_cancel ok\n");
  return 0;
}
