// Verify full child thread repair from both main and secondary callers:
// - singleton thread list, libc.threads_minus_1 == 0, libc.need_locks == 0,
//   libc.threaded preserved;
// - deferred detached-stack free is NOT called during child repair;
// - caller TLS, stack, errno, TSD values, cancel settings and cleanup frames
//   are preserved while pending cancel/result/detach_state/robust_list/
//   stdio_locks are cleanly repaired;
// - application mutex bytes are untouched, and a secondary child never falsely
//   matches an errorcheck mutex held by parent main (WASI_INITIAL_THREAD_TID),
//   while caller-owned atfork mutexes still unlock;
// - a FILE that another thread of the parent held is free, as in glibc, and one
//   that the caller held stays its own;
// - warm heap growth succeeds in the child, and execve hands the kernel the
//   caller's own lists;
// - vanished-thread TSD destructors and parent buffered stdout never run.
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wasi/waffle_start.h>

#include "libc.h"
#include "pthread_impl.h"
#include "stdio_impl.h"

extern void enter_thread(int id, void *args);

static const char *scenario;
static void *pending_arg;
static int next_tid = 2;
static int free_calls_in_child;
static int in_child_repair_window;
static int dtor_calls;
static int exec_calls;
static char *const exec_argv[] = {"/bin/missing", "arg1", NULL};
static char *const exec_env[] = {"K=V", NULL};
static int cleanup_popped;

static pthread_key_t tsd_key;
static _Thread_local int tls_tag;
static pthread_mutex_t peer_mtx;
static pthread_mutex_t caller_atfork_mtx;
static unsigned char peer_mtx_snapshot[sizeof(pthread_mutex_t)];
static FILE *peer_file;
static FILE *caller_file;

static void require(int cond) {
  if (!cond) __builtin_trap();
}

void __real_free(void *p);
void __wrap_free(void *p) {
  if (in_child_repair_window && p != NULL) free_calls_in_child++;
  __real_free(p);
}

int32_t __wrap___wasi_thread_spawn(void *arg) {
  pending_arg = arg;
  return next_tid++;
}

// A secondary thread's exit announcement; Wasmtime has no runtime_proc.
int32_t __wrap___waffle_rp_thread_exit(void) { return 0; }

int32_t __waffle_runtime_signal(int32_t sig, int32_t mode) {
  (void)sig;
  (void)mode;
  return 0;
}
int32_t __waffle_rp_signal(int32_t sig, int32_t mode) {
  (void)sig;
  (void)mode;
  return 0;
}
int32_t __waffle_rp_fork_reserve(void) { return 0; }
int32_t __wafflify_suspend(int32_t arena, int32_t len) {
  (void)arena;
  (void)len;
  return 1;
}
int32_t __waffle_rp_fork_resume(void) {
  in_child_repair_window = 1;
  return 0;
}
int32_t __waffle_rp_exec(const struct waffle_exec *request, uint32_t size) {
  require(size == sizeof *request);
  require(strcmp(request->path, "/bin/missing") == 0);
  require(request->argv == exec_argv && request->envp == exec_env);
  exec_calls++;
  return -ENOENT;
}

static void tsd_dtor(void *val) {
  (void)val;
  dtor_calls++;
}

static void on_prepare(void) { require(pthread_mutex_lock(&caller_atfork_mtx) == 0); }
static void on_parent(void) { require(pthread_mutex_unlock(&caller_atfork_mtx) == 0); }
static void on_child(void) {
  in_child_repair_window = 0;
  // Caller-owned errorcheck mutex locked in prepare MUST unlock cleanly in child.
  require(pthread_mutex_unlock(&caller_atfork_mtx) == 0);
}

static void cleanup_cb(void *arg) {
  int *flag = arg;
  *flag = 1;
}

static void init_errorcheck_mutex(pthread_mutex_t *m) {
  pthread_mutexattr_t attr;
  require(pthread_mutexattr_init(&attr) == 0);
  require(pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK) == 0);
  require(pthread_mutex_init(m, &attr) == 0);
  require(pthread_mutexattr_destroy(&attr) == 0);
}

static void verify_warm_heap_and_exec(const unsigned char *warm_buf) {
  // Warm heap bytes must survive fork intact.
  for (size_t i = 0; i < 64; i++) require(warm_buf[i] == (unsigned char)(0xa0 + i));

  // Child allocation + linear-memory growth must work cleanly.
  size_t grow_bytes = 256 * 1024;
  unsigned char *big = malloc(grow_bytes);
  require(big != NULL);
  big[0] = 0x11;
  big[grow_bytes - 1] = 0x22;
  unsigned char *bigger = realloc(big, grow_bytes * 2);
  require(bigger != NULL && bigger[0] == 0x11 && bigger[grow_bytes - 1] == 0x22);
  free(bigger);

  errno = 0;
  require(execve(exec_argv[0], exec_argv, exec_env) == -1 && errno == ENOENT);
  require(exec_calls == 1);
}

// The vanished thread's FILE is free and the caller's own is still locked.
static void verify_files(pthread_t self) {
  require(caller_file->lock == self->tid && caller_file->lockcount == 1);
  funlockfile(caller_file);
  require(caller_file->lock == 0);
  require(peer_file->lock == 0 && peer_file->lockcount == 0);
  require(ftrylockfile(peer_file) == 0);
  funlockfile(peer_file);
  require(self->stdio_locks == NULL);
}

static void *detached_exit_routine(void *arg) {
  require(pthread_setspecific(tsd_key, arg) == 0);
  return arg;
}

static void *secondary_fork_routine(void *arg) {
  unsigned char *warm_buf = arg;
  pthread_t self = __pthread_self();
  require(self->tid == 3);
  require(self->detach_state == DT_DETACHED);

  flockfile(caller_file);
  tls_tag = 0x5ec0;
  require(pthread_setspecific(tsd_key, (void *)0xbeef) == 0);

  // Set caller cancel state + cleanup frame + simulated pending cancel.
  int old_state = 0;
  require(pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old_state) == 0);
  self->cancel = 1;
  errno = EXDEV;

  int popped = 0;
  pthread_cleanup_push(cleanup_cb, &popped);

  pid_t pid = fork();
  require(pid == 0);

  // Deferred-free stack of the earlier detached thread MUST NOT have been freed.
  require(free_calls_in_child == 0);
  require(dtor_calls == 1); // Only from the pre-fork detached exit, none during fork!

  // Singleton list & libc counts.
  require(self->prev == self && self->next == self);
  require(libc.threads_minus_1 == 0 && libc.need_locks == 0 && libc.threaded == 1);

  // Distinct nonzero local tid (must NOT collide with parent main's WASI_INITIAL_THREAD_TID).
  require(self->tid == 3 && self->tid != WASI_INITIAL_THREAD_TID);
  require(self->detach_state == DT_JOINABLE);
  require(self->result == NULL && self->cancel == 0 && self->timer_id == 0);
  require(self->killlock == 0);
  require(self->robust_list.head == &self->robust_list.head);
  require(self->robust_list.off == 0 && self->robust_list.pending == 0);
  require(self->stdio_locks == NULL);

  // Caller TLS, TSD, errno, cancel settings and cleanup frame preserved.
  require(tls_tag == 0x5ec0);
  require(pthread_getspecific(tsd_key) == (void *)0xbeef);
  require(errno == EXDEV);
  require(self->canceldisable == PTHREAD_CANCEL_DISABLE);
  require(self->cancelbuf != NULL);

  // Parent main's errorcheck mutex MUST be byte-for-byte unchanged
  // AND must NOT falsely match the secondary child's identity!
  require(memcmp(&peer_mtx, peer_mtx_snapshot, sizeof peer_mtx) == 0);
  require(pthread_mutex_unlock(&peer_mtx) == EPERM);
  require(memcmp(&peer_mtx, peer_mtx_snapshot, sizeof peer_mtx) == 0);
  verify_files(self);

  verify_warm_heap_and_exec(warm_buf);

  pthread_cleanup_pop(1);
  cleanup_popped = popped;
  require(cleanup_popped == 1);

  // Returning from the secondary start routine as child leader takes _Exit(0),
  // skipping TSD destructors and buffered parent stdout.
  return (void *)0xdead;
}

static void run_main_caller(unsigned char *warm_buf) {
  // Spawn a detached thread that exits so map_base_deferred_free is populated.
  pthread_attr_t attr;
  require(pthread_attr_init(&attr) == 0);
  require(pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) == 0);
  pthread_t t_det;
  require(pthread_create(&t_det, &attr, detached_exit_routine, (void *)0x11) == 0);
  enter_thread(2, pending_arg);
  require(dtor_calls == 1);

  // Spawn a live sibling that stays on the thread list (never enters exit).
  pthread_t t_live;
  require(pthread_create(&t_live, NULL, detached_exit_routine, (void *)0x22) == 0);
  require(libc.threads_minus_1 == 1 && libc.need_locks == 1);
  pthread_t self = __pthread_self();
  require(self->next != self && self->prev != self);

  // Simulate sibling (tid 3) holding peer_mtx and peer_file, with a waiter.
  peer_mtx._m_lock = 3;
  peer_file->lock = 3 | MAYBE_WAITERS;
  peer_file->lockcount = 1;
  flockfile(caller_file);
  memcpy(peer_mtx_snapshot, &peer_mtx, sizeof peer_mtx);

  tls_tag = 0x1a1a;
  require(pthread_setspecific(tsd_key, (void *)0xcafe) == 0);
  int old_state = 0;
  require(pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old_state) == 0);
  self->cancel = 1;
  errno = EROFS;

  int popped = 0;
  pthread_cleanup_push(cleanup_cb, &popped);

  pid_t pid = fork();
  require(pid == 0);

  require(free_calls_in_child == 0);
  require(dtor_calls == 1);
  require(self->prev == self && self->next == self);
  require(libc.threads_minus_1 == 0 && libc.need_locks == 0 && libc.threaded == 1);
  require(self->tid == WASI_INITIAL_THREAD_TID);
  require(self->detach_state == DT_JOINABLE);
  require(self->result == NULL && self->cancel == 0 && self->timer_id == 0);
  require(self->killlock == 0);
  require(self->robust_list.head == &self->robust_list.head);
  require(self->robust_list.off == 0 && self->robust_list.pending == 0);
  require(self->stdio_locks == NULL);

  require(tls_tag == 0x1a1a);
  require(pthread_getspecific(tsd_key) == (void *)0xcafe);
  require(errno == EROFS);
  require(self->canceldisable == PTHREAD_CANCEL_DISABLE);
  require(self->cancelbuf != NULL);

  // Vanished sibling's mutex must be byte-for-byte unchanged and busy.
  require(memcmp(&peer_mtx, peer_mtx_snapshot, sizeof peer_mtx) == 0);
  require(pthread_mutex_unlock(&peer_mtx) == EPERM);
  verify_files(self);

  verify_warm_heap_and_exec(warm_buf);

  pthread_cleanup_pop(1);
  require(popped == 1);
  require(pthread_attr_destroy(&attr) == 0);
  _Exit(0);
}

static void run_secondary_caller(unsigned char *warm_buf) {
  pthread_attr_t attr;
  require(pthread_attr_init(&attr) == 0);
  require(pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) == 0);

  // First detached peer exits to leave map_base_deferred_free non-NULL.
  pthread_t t_det;
  require(pthread_create(&t_det, &attr, detached_exit_routine, (void *)0x11) == 0);
  enter_thread(2, pending_arg);
  require(dtor_calls == 1);

  // Parent main (WASI_INITIAL_THREAD_TID) holds peer_mtx and peer_file!
  require(__pthread_self()->tid == WASI_INITIAL_THREAD_TID);
  require(pthread_mutex_lock(&peer_mtx) == 0);
  flockfile(peer_file);
  require((peer_file->lock & ~MAYBE_WAITERS) == WASI_INITIAL_THREAD_TID);
  memcpy(peer_mtx_snapshot, &peer_mtx, sizeof peer_mtx);

  // Second detached peer (tid 3) calls fork() and lands as child.
  pthread_t t_sec;
  require(pthread_create(&t_sec, &attr, secondary_fork_routine, warm_buf) == 0);
  enter_thread(3, pending_arg);
  // Secondary child took _Exit(0); reaching here means child repair failed.
  __builtin_trap();
}

int main(int argc, char **argv) {
  require(argc == 2);
  scenario = argv[1];

  init_errorcheck_mutex(&peer_mtx);
  init_errorcheck_mutex(&caller_atfork_mtx);
  require(pthread_atfork(on_prepare, on_parent, on_child) == 0);
  require(pthread_key_create(&tsd_key, tsd_dtor) == 0);

  // Buffer output on stdout to prove child _Exit never flushes parent buffers.
  require(fputs("PARENT_BUFFERED", stdout) != EOF);

  // Create distinct FILE objects (memstream) to test FILE lock ownership.
  char *mem_buf = NULL;
  size_t mem_len = 0;
  peer_file = open_memstream(&mem_buf, &mem_len);
  require(peer_file != NULL);
  char *caller_buf = NULL;
  size_t caller_len = 0;
  caller_file = open_memstream(&caller_buf, &caller_len);
  require(caller_file != NULL);

  unsigned char *warm_buf = malloc(128);
  require(warm_buf != NULL);
  for (size_t i = 0; i < 64; i++) warm_buf[i] = (unsigned char)(0xa0 + i);

  if (strcmp(scenario, "main") == 0) {
    run_main_caller(warm_buf);
  } else if (strcmp(scenario, "secondary") == 0) {
    run_secondary_caller(warm_buf);
  } else {
    return 2;
  }
  return 0;
}
