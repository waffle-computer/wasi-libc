// Verify D1 threaded fork lock ordering, reverse unwind, nonblocking ofl/syslog
// contention, zero copied waiters before child dispatch, preopens cold/populated/
// reset, cwd fallback/kernel routes, and first/last-peer need_locks transitions.
#define _WASI_EMULATED_MMAN
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include <wasi/libc.h>
#include <wasi/waffle_posix.h>
#include <wasi/waffle_signal_modes.h>

#include "libc.h"
#include "lock.h"
#include "pthread_impl.h"
#include "stdio_impl.h"

extern void enter_thread(int id, void *args);

extern hidden volatile int __waffle_stdio_ofl_lock;
extern hidden volatile int __waffle_syslog_lock;
extern hidden volatile int __locale_lock;
extern hidden volatile int __waffle_atexit_lock;
extern hidden volatile int __waffle_at_quick_exit_lock;
extern hidden volatile int __waffle_random_lock;
extern hidden volatile int __waffle_tz_lock;
extern volatile int __wasilibc_cwd_lock;
extern hidden volatile int __waffle_preopens_lock;
extern hidden volatile int __waffle_mman_lock;
extern hidden volatile int __waffle_sem_lock;

enum event_kind {
  EV_PREPARE = 1,
  EV_DEFER_ENTER,
  EV_L_FORK,
  EV_L_PTC,
  EV_L_OFL,
  EV_OFL_BUSY,
  EV_L_SYSLOG,
  EV_SYSLOG_BUSY,
  EV_L_LOCALE,
  EV_L_ATEXIT,
  EV_L_AT_QUICK_EXIT,
  EV_L_RANDOM,
  EV_L_TZ,
  EV_L_CWD,
  EV_L_PREOPENS,
  EV_L_MMAN,
  EV_L_SEM,
  EV_L_SIGNAL,
  EV_L_KEY,
  EV_L_KILLLOCK,
  EV_L_TL,
  EV_L_MALLOC,
  EV_RESERVE,
  EV_SUSPEND,
  EV_RESUME,
  EV_U_MALLOC,
  EV_U_TL,
  EV_U_KILLLOCK,
  EV_U_KEY,
  EV_U_SIGNAL,
  EV_U_SEM,
  EV_U_MMAN,
  EV_U_PREOPENS,
  EV_U_CWD,
  EV_U_RANDOM,
  EV_U_TZ,
  EV_U_AT_QUICK_EXIT,
  EV_U_ATEXIT,
  EV_U_LOCALE,
  EV_U_SYSLOG,
  EV_U_OFL,
  EV_U_PTC,
  EV_U_FORK,
  EV_R_MALLOC,
  EV_R_TL,
  EV_R_KEY,
  EV_R_SIGNAL,
  EV_R_PTC,
  EV_R_FORK,
  EV_DEFER_EXIT,
  EV_PARENT_CB,
  EV_CHILD_CB,
};

static int events[128];
static int event_count;
static int tracing;
static int in_critical_section;
static int wake_count;
static int reserve_rc;
static int resume_rc;
static int inject_child_waiters;
static int verify_child_unlocked_before_dispatch;
static int hold_ofl_in_prepare;
static int hold_syslog_in_prepare;
static int cwd_route_mode = __WAFFLE_CWD_PREOPENS;
static int prestat_calls;
static void *pending_thread_arg;
static int next_tid = 2;

static void require(int cond) {
  if (!cond) __builtin_trap();
}

static void record(int ev) {
  if (!tracing) return;
  require(event_count < (int)(sizeof events / sizeof events[0]));
  events[event_count++] = ev;
}

static void reset_trace(void) {
  event_count = 0;
  wake_count = 0;
}

static int word_event(volatile int *l, int unlock) {
  if (l == &__waffle_stdio_ofl_lock) return unlock ? EV_U_OFL : EV_L_OFL;
  if (l == &__waffle_syslog_lock) return unlock ? EV_U_SYSLOG : EV_L_SYSLOG;
  if (l == &__locale_lock) return unlock ? EV_U_LOCALE : EV_L_LOCALE;
  if (l == &__waffle_atexit_lock) return unlock ? EV_U_ATEXIT : EV_L_ATEXIT;
  if (l == &__waffle_at_quick_exit_lock)
    return unlock ? EV_U_AT_QUICK_EXIT : EV_L_AT_QUICK_EXIT;
  if (l == &__waffle_random_lock) return unlock ? EV_U_RANDOM : EV_L_RANDOM;
  if (l == &__waffle_tz_lock) return unlock ? EV_U_TZ : EV_L_TZ;
  if (l == &__wasilibc_cwd_lock) return unlock ? EV_U_CWD : EV_L_CWD;
  if (l == &__waffle_preopens_lock) return unlock ? EV_U_PREOPENS : EV_L_PREOPENS;
  if (l == &__waffle_mman_lock) return unlock ? EV_U_MMAN : EV_L_MMAN;
  if (l == &__waffle_sem_lock) return unlock ? EV_U_SEM : EV_L_SEM;
  if (l == &__pthread_self()->killlock) return unlock ? EV_U_KILLLOCK : EV_L_KILLLOCK;
  return 0;
}

void __real___fork_lock(void);
void __real___fork_unlock(void);
void __real___fork_reset(void);
void __real___inhibit_ptc(void);
void __real___release_ptc(void);
void __real___reset_ptc(void);
int __real___trylock(volatile int *l);
void __real___lock(volatile int *l);
void __real___unlock(volatile int *l);
void __real___wake(volatile void *addr, int cnt, int priv);
void __real___waffle_signal_atfork(int who);
void __real___pthread_key_atfork(int who);
void __real___waffle_tl_atfork(int who);
void __real___malloc_atfork(int who);
void *__real_malloc(size_t size);
void __real_free(void *ptr);
__wasi_errno_t __real___wasi_fd_prestat_get(__wasi_fd_t fd, __wasi_prestat_t *buf);

void __wrap___fork_lock(void) {
  record(EV_L_FORK);
  __real___fork_lock();
}
void __wrap___fork_unlock(void) {
  record(EV_U_FORK);
  __real___fork_unlock();
}
void __wrap___fork_reset(void) {
  record(EV_R_FORK);
  __real___fork_reset();
}
void __wrap___inhibit_ptc(void) {
  record(EV_L_PTC);
  __real___inhibit_ptc();
}
void __wrap___release_ptc(void) {
  record(EV_U_PTC);
  __real___release_ptc();
}
void __wrap___reset_ptc(void) {
  record(EV_R_PTC);
  __real___reset_ptc();
}

int __wrap___trylock(volatile int *l) {
  int r = __real___trylock(l);
  if (r != 0) {
    if (l == &__waffle_stdio_ofl_lock) record(EV_OFL_BUSY);
    else if (l == &__waffle_syslog_lock) record(EV_SYSLOG_BUSY);
    return r;
  }
  int ev = word_event(l, 0);
  if (ev) record(ev);
  return 0;
}

void __wrap___lock(volatile int *l) {
  int ev = word_event(l, 0);
  if (ev) record(ev);
  __real___lock(l);
}

void __wrap___unlock(volatile int *l) {
  int ev = word_event(l, 1);
  if (ev) record(ev);
  __real___unlock(l);
}

void __wrap___wake(volatile void *addr, int cnt, int priv) {
  wake_count++;
  __real___wake(addr, cnt, priv);
}

static int atfork_event(int who, int lock_ev, int unlock_ev, int reset_ev) {
  if (who < 0) return lock_ev;
  if (who == 0) return unlock_ev;
  return reset_ev;
}

void __wrap___waffle_signal_atfork(int who) {
  record(atfork_event(who, EV_L_SIGNAL, EV_U_SIGNAL, EV_R_SIGNAL));
  __real___waffle_signal_atfork(who);
}

void __wrap___pthread_key_atfork(int who) {
  record(atfork_event(who, EV_L_KEY, EV_U_KEY, EV_R_KEY));
  __real___pthread_key_atfork(who);
}

void __wrap___waffle_tl_atfork(int who) {
  record(atfork_event(who, EV_L_TL, EV_U_TL, EV_R_TL));
  __real___waffle_tl_atfork(who);
}

void __wrap___malloc_atfork(int who) {
  record(atfork_event(who, EV_L_MALLOC, EV_U_MALLOC, EV_R_MALLOC));
  __real___malloc_atfork(who);
}

void *__wrap_malloc(size_t size) {
  require(!in_critical_section);
  return __real_malloc(size);
}

void __wrap_free(void *ptr) {
  require(!in_critical_section);
  __real_free(ptr);
}

__wasi_errno_t __wrap___wasi_fd_prestat_get(__wasi_fd_t fd, __wasi_prestat_t *buf) {
  prestat_calls++;
  return __real___wasi_fd_prestat_get(fd, buf);
}

int32_t __wrap___wasi_thread_spawn(void *arg) {
  pending_thread_arg = arg;
  return next_tid++;
}

int32_t __waffle_cwd_route_hook(void) { return cwd_route_mode; }
__wasi_errno_t __waffle_getcwd_hook(char *buf, uint32_t cap, uint32_t *used) {
  static const char kcwd[] = "/kdir";
  *used = sizeof kcwd - 1;
  if (cap < *used) return __WASI_ERRNO_RANGE;
  memcpy(buf, kcwd, *used);
  return 0;
}

int __waffle_runtime_signal(int sig, int mode) {
  (void)sig;
  (void)mode;
  return 0;
}
int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  (void)how;
  (void)set;
  if (old) *old = 0;
  return 0;
}
int __waffle_runtime_claim_signal(void *raw) {
  (void)raw;
  return 0;
}

static void assert_all_words_zero(void) {
  require(__waffle_stdio_ofl_lock == 0);
  require(__waffle_syslog_lock == 0);
  require(__locale_lock == 0);
  require(__waffle_atexit_lock == 0);
  require(__waffle_at_quick_exit_lock == 0);
  require(__waffle_random_lock == 0);
  require(__waffle_tz_lock == 0);
  require(__wasilibc_cwd_lock == 0);
  require(__waffle_preopens_lock == 0);
  require(__waffle_mman_lock == 0);
  require(__waffle_sem_lock == 0);
  require(__pthread_self()->killlock == 0);
  require(__thread_list_lock == 0);
}

int32_t __waffle_rp_signal(int32_t sig, int32_t mode) {
  (void)sig;
  if (mode == RP_SIGNAL_CRITICAL_ENTER) {
    in_critical_section = 1;
    record(EV_DEFER_ENTER);
  } else if (mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH) {
    in_critical_section = 0;
    if (verify_child_unlocked_before_dispatch) {
      // Every internal lock and waiter must be clear BEFORE signal dispatch
      // and BEFORE child callbacks, with zero wakes emitted in the child.
      assert_all_words_zero();
      require(wake_count == 0);
      require(libc.threads_minus_1 == 0 && libc.need_locks == 0);
    }
    record(EV_DEFER_EXIT);
  }
  return 0;
}

int32_t __waffle_rp_fork_reserve(void) {
  record(EV_RESERVE);
  return reserve_rc;
}

int32_t __wafflify_suspend(int32_t arena, int32_t len) {
  (void)arena;
  (void)len;
  record(EV_SUSPEND);
  return 1;
}

int32_t __waffle_rp_fork_resume(void) {
  record(EV_RESUME);
  if (resume_rc == 0 && inject_child_waiters) {
    // Simulate parent congestion/waiter counts copied into the child image.
    __waffle_stdio_ofl_lock = INT_MIN + 3;
    __waffle_syslog_lock = INT_MIN + 3;
    __locale_lock = INT_MIN + 3;
    __waffle_atexit_lock = INT_MIN + 3;
    __waffle_at_quick_exit_lock = INT_MIN + 3;
    __waffle_random_lock = INT_MIN + 3;
    __waffle_tz_lock = INT_MIN + 3;
    __wasilibc_cwd_lock = INT_MIN + 3;
    __waffle_preopens_lock = INT_MIN + 3;
    __waffle_mman_lock = INT_MIN + 3;
    __waffle_sem_lock = INT_MIN + 3;
    __pthread_self()->killlock = INT_MIN + 3;
  }
  return resume_rc;
}

static void expect_trace(const int *want, int n) {
  require(event_count == n);
  for (int i = 0; i < n; i++) require(events[i] == want[i]);
}

static void on_prepare(void) {
  record(EV_PREPARE);
  if (hold_ofl_in_prepare) {
    int saved = tracing;
    tracing = 0;
    (void)__ofl_lock();
    tracing = saved;
  }
  if (hold_syslog_in_prepare) {
    a_store(&__waffle_syslog_lock, INT_MIN + 1);
  }
}

static void on_parent(void) {
  record(EV_PARENT_CB);
  if (hold_ofl_in_prepare) {
    int saved = tracing;
    tracing = 0;
    __ofl_unlock();
    tracing = saved;
  }
  if (hold_syslog_in_prepare) {
    a_store(&__waffle_syslog_lock, 0);
  }
}

static void on_child(void) { record(EV_CHILD_CB); }

static void dummy_atexit(void) {}
static void dummy_quick_exit(void) {}
static void dummy_sighandler(int sig) { (void)sig; }
static void *noop_thread(void *arg) { return arg; }

int main(void) {
  // Touch every optional provider through its public API so all internal
  // locks are linked and active.
  require(pthread_atfork(on_prepare, on_parent, on_child) == 0);
  require(atexit(dummy_atexit) == 0);
  require(at_quick_exit(dummy_quick_exit) == 0);
  setlogmask(LOG_UPTO(LOG_INFO));
  require(setlocale(LC_ALL, "C") != NULL);
  tzset();
  srandom(12345u);
  (void)random();

  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = dummy_sighandler;
  require(sigaction(SIGUSR1, &sa, NULL) == 0);

  pthread_key_t key;
  require(pthread_key_create(&key, NULL) == 0);
  require(pthread_setspecific(key, (void *)0x1234) == 0);

  void *mapped = mmap(NULL, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  require(mapped != MAP_FAILED);
  memset(mapped, 0x5a, 64);
  sem_t unopened;
  require(sem_close(&unopened) == -1 && errno == EINVAL);

  // 1. Preopens cold across fork (before any path resolution).
  __wasilibc_reset_preopens();
  prestat_calls = 0;
  reserve_rc = 0;
  resume_rc = 11;
  require(fork() == 11);
  require(prestat_calls == 0);

  // Populate preopens and verify cwd fallback + preopens across fork.
  __wasilibc_populate_preopens();
  require(prestat_calls > 0);
  require(chdir("/") == 0);
  char *cwd = getcwd(NULL, 0);
  require(cwd && strcmp(cwd, "/") == 0);
  free(cwd);

  // 2. First-peer transition: fork before pthread_create (need_locks == 0),
  //    then spawn first peer (need_locks == 1).
  require(libc.need_locks == 0);
  require(fork() == 11);

  pthread_t t1;
  require(pthread_create(&t1, NULL, noop_thread, (void *)0x77) == 0);
  require(libc.need_locks == 1 && libc.threads_minus_1 == 1);

  // 3. Exact lock acquisition order and strict reverse release order:
  //    (a) parent success
  static const int want_parent[] = {
      EV_PREPARE, EV_DEFER_ENTER,
      EV_L_FORK, EV_L_PTC, EV_L_OFL, EV_L_SYSLOG, EV_L_LOCALE, EV_L_ATEXIT,
      EV_L_AT_QUICK_EXIT, EV_L_RANDOM, EV_L_TZ, EV_L_CWD, EV_L_PREOPENS, EV_L_MMAN, EV_L_SEM,
      EV_L_SIGNAL, EV_L_KEY, EV_L_KILLLOCK, EV_L_TL, EV_L_MALLOC,
      EV_RESERVE, EV_SUSPEND, EV_RESUME,
      EV_U_MALLOC, EV_U_TL, EV_U_KILLLOCK, EV_U_KEY, EV_U_SIGNAL, EV_U_SEM, EV_U_MMAN,
      EV_U_PREOPENS, EV_U_CWD, EV_U_TZ, EV_U_RANDOM, EV_U_AT_QUICK_EXIT, EV_U_ATEXIT,
      EV_U_LOCALE, EV_U_SYSLOG, EV_U_OFL, EV_U_PTC, EV_U_FORK,
      EV_DEFER_EXIT, EV_PARENT_CB,
  };
  reset_trace();
  tracing = 1;
  reserve_rc = 0;
  resume_rc = 101;
  require(fork() == 101);
  tracing = 0;
  expect_trace(want_parent, (int)(sizeof want_parent / sizeof want_parent[0]));
  assert_all_words_zero();

  //    (b) reserve refusal: skips suspend/resume, strict reverse unwind
  static const int want_refused[] = {
      EV_PREPARE, EV_DEFER_ENTER,
      EV_L_FORK, EV_L_PTC, EV_L_OFL, EV_L_SYSLOG, EV_L_LOCALE, EV_L_ATEXIT,
      EV_L_AT_QUICK_EXIT, EV_L_RANDOM, EV_L_TZ, EV_L_CWD, EV_L_PREOPENS, EV_L_MMAN, EV_L_SEM,
      EV_L_SIGNAL, EV_L_KEY, EV_L_KILLLOCK, EV_L_TL, EV_L_MALLOC,
      EV_RESERVE,
      EV_U_MALLOC, EV_U_TL, EV_U_KILLLOCK, EV_U_KEY, EV_U_SIGNAL, EV_U_SEM, EV_U_MMAN,
      EV_U_PREOPENS, EV_U_CWD, EV_U_TZ, EV_U_RANDOM, EV_U_AT_QUICK_EXIT, EV_U_ATEXIT,
      EV_U_LOCALE, EV_U_SYSLOG, EV_U_OFL, EV_U_PTC, EV_U_FORK,
      EV_DEFER_EXIT, EV_PARENT_CB,
  };
  reset_trace();
  tracing = 1;
  reserve_rc = -EAGAIN;
  errno = 0;
  require(fork() == -1 && errno == EAGAIN);
  tracing = 0;
  expect_trace(want_refused, (int)(sizeof want_refused / sizeof want_refused[0]));
  assert_all_words_zero();

  //    (c) resume error: exact reverse unwind
  reset_trace();
  tracing = 1;
  reserve_rc = 0;
  resume_rc = -ENOMEM;
  errno = 0;
  require(fork() == -1 && errno == ENOMEM);
  tracing = 0;
  expect_trace(want_parent, (int)(sizeof want_parent / sizeof want_parent[0]));
  assert_all_words_zero();

  // 4. Nonblocking ofl contention -> EAGAIN, exact prefix unwind, zero reserve
  static const int want_ofl_busy[] = {
      EV_PREPARE, EV_DEFER_ENTER,
      EV_L_FORK, EV_L_PTC, EV_OFL_BUSY,
      EV_U_PTC, EV_U_FORK,
      EV_DEFER_EXIT, EV_PARENT_CB,
  };
  reset_trace();
  hold_ofl_in_prepare = 1;
  tracing = 1;
  errno = 0;
  require(fork() == -1 && errno == EAGAIN);
  tracing = 0;
  hold_ofl_in_prepare = 0;
  expect_trace(want_ofl_busy, (int)(sizeof want_ofl_busy / sizeof want_ofl_busy[0]));
  assert_all_words_zero();

  // 5. Nonblocking syslog contention -> EAGAIN, exact prefix unwind (incl. ofl)
  static const int want_syslog_busy[] = {
      EV_PREPARE, EV_DEFER_ENTER,
      EV_L_FORK, EV_L_PTC, EV_L_OFL, EV_SYSLOG_BUSY,
      EV_U_OFL, EV_U_PTC, EV_U_FORK,
      EV_DEFER_EXIT, EV_PARENT_CB,
  };
  reset_trace();
  hold_syslog_in_prepare = 1;
  tracing = 1;
  errno = 0;
  require(fork() == -1 && errno == EAGAIN);
  tracing = 0;
  hold_syslog_in_prepare = 0;
  expect_trace(want_syslog_busy, (int)(sizeof want_syslog_busy / sizeof want_syslog_busy[0]));
  assert_all_words_zero();

  // 6. Last-peer transition (need_locks: 1 -> -1 -> 0) and fresh peer (0 -> 1).
  enter_thread(2, pending_thread_arg);
  void *joined = NULL;
  require(pthread_join(t1, &joined) == 0 && joined == (void *)0x77);
  require(libc.threads_minus_1 == 0 && libc.need_locks == -1);
  reserve_rc = 0;
  resume_rc = 102;
  require(fork() == 102);
  require(libc.need_locks == 0);
  assert_all_words_zero();

  // Spawn again so need_locks returns to 1 for the child-reset proof.
  pthread_t t2;
  require(pthread_create(&t2, NULL, noop_thread, NULL) == 0);
  require(libc.need_locks == 1 && libc.threads_minus_1 == 1);

  // Switch cwd to kernel route and verify across child fork.
  cwd_route_mode = __WAFFLE_CWD_KERNEL;
  cwd = getcwd(NULL, 0);
  require(cwd && strcmp(cwd, "/kdir") == 0);
  free(cwd);

  // 7. Child path with injected copied waiters: zero __unlock / zero __wake,
  //    all locks clear BEFORE RP_SIGNAL_CRITICAL_EXIT_DISPATCH and child cb.
  static const int want_child[] = {
      EV_PREPARE, EV_DEFER_ENTER,
      EV_L_FORK, EV_L_PTC, EV_L_OFL, EV_L_SYSLOG, EV_L_LOCALE, EV_L_ATEXIT,
      EV_L_AT_QUICK_EXIT, EV_L_RANDOM, EV_L_TZ, EV_L_CWD, EV_L_PREOPENS, EV_L_MMAN, EV_L_SEM,
      EV_L_SIGNAL, EV_L_KEY, EV_L_KILLLOCK, EV_L_TL, EV_L_MALLOC,
      EV_RESERVE, EV_SUSPEND, EV_RESUME,
      EV_R_MALLOC, EV_R_TL, EV_R_KEY, EV_R_SIGNAL, EV_R_PTC, EV_R_FORK,
      EV_DEFER_EXIT, EV_CHILD_CB,
  };
  reset_trace();
  inject_child_waiters = 1;
  verify_child_unlocked_before_dispatch = 1;
  tracing = 1;
  reserve_rc = 0;
  resume_rc = 0;
  require(fork() == 0);
  tracing = 0;
  inject_child_waiters = 0;
  verify_child_unlocked_before_dispatch = 0;
  expect_trace(want_child, (int)(sizeof want_child / sizeof want_child[0]));
  assert_all_words_zero();
  require(wake_count == 0);

  // Verify every protected subsystem remains usable and coherent in the child.
  struct sigaction old_sa;
  require(sigaction(SIGUSR1, NULL, &old_sa) == 0 && old_sa.sa_handler == dummy_sighandler);
  require(pthread_getspecific(key) == (void *)0x1234);
  pthread_key_t key2;
  require(pthread_key_create(&key2, NULL) == 0 && pthread_key_delete(key2) == 0);
  require(pthread_key_delete(key) == 0);

  require(((unsigned char *)mapped)[0] == 0x5a);
  require(msync(mapped, 65536, MS_SYNC) == 0);
  require(munmap(mapped, 65536) == 0);

  cwd = getcwd(NULL, 0);
  require(cwd && strcmp(cwd, "/kdir") == 0);
  free(cwd);
  cwd_route_mode = __WAFFLE_CWD_PREOPENS;
  cwd = getcwd(NULL, 0);
  require(cwd && strcmp(cwd, "/") == 0);
  free(cwd);

  // Reset preopens in child, fork again, and re-populate cleanly.
  __wasilibc_reset_preopens();
  prestat_calls = 0;
  resume_rc = 103;
  require(fork() == 103);
  require(prestat_calls == 0);
  __wasilibc_populate_preopens();
  require(prestat_calls > 0);

  // A child must be able to use the timezone inherited at the snapshot.
  struct tm local;
  time_t epoch = 0;
  require(localtime_r(&epoch, &local) == &local);
  require(local.tm_hour == 5 && local.tm_min == 30);

  // Exercise locale, random, syslog, ofl, and dlmalloc after child repair.
  require(setlocale(LC_ALL, NULL) != NULL);
  (void)random();
  setlogmask(LOG_UPTO(LOG_ERR));
  (void)__ofl_lock();
  __ofl_unlock();
  void *p = malloc(256);
  require(p != NULL);
  free(p);

  _Exit(0);
}
