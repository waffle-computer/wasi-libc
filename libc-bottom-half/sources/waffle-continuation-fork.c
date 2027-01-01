// fork() for Waffle's opt-in continuation profile (waffle-continuation-fork.o).
//
// The program is built with -D_WAFFLE_CONTINUATION_FORK and post-processed by
// the wafflify pass, which replaces the wafflify.suspend import below with a
// generated function. The pass captures the call stack into the arena and
// returns from _start; the runtime copies the image into a child instance and
// rewinds both instances back into this function, where wafflify.suspend
// returns WAFFLIFY_RESUMED in each. A module that still imports wafflify.* is
// refused by the runtime loader, so this object is only usable after the pass.
//
// fork() makes three runtime calls, in order:
// 1. runtime_proc.fork_reserve() admits and stages the fork, returning 0 or
//    -errno. The private profile defers signals on success. The threaded
//    profile defers before taking the arena and creation locks, so no
//    handler can run while a lock is held, even on refusal.
// 2. wafflify.suspend(arena, len) captures and later resumes.
// 3. runtime_proc.fork_resume() returns 0 in the child, or the child's PID or
//    -errno in the parent.

// <unistd.h> declares fork() only in the continuation profile; the declaration
// is checked against the definition below.
#define _WAFFLE_CONTINUATION_FORK
#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-continuation-fork.c is only built for WASI preview 1"
#endif

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>
#include <wasi/waffle_continuation_arena.h>
#include <wasi/waffle_signal_modes.h>

#include "libc.h"
#if defined(__wasm_atomics__) && defined(_REENTRANT)
#define WAFFLE_THREADED_FORK 1
#include "pthread_impl.h"
#else
#include <wasi/waffle_vfork.h>
#endif

#define RUNTIME_PROC(name) \
  __attribute__((__import_module__("runtime_proc"), __import_name__(name)))

RUNTIME_PROC("fork_reserve") extern int32_t __waffle_rp_fork_reserve(void);
RUNTIME_PROC("fork_resume") extern int32_t __waffle_rp_fork_resume(void);
RUNTIME_PROC("signal") extern int32_t __waffle_rp_signal(int32_t signal, int32_t mode);

__attribute__((__visibility__("hidden"), __aligned__(WAFFLE_FORK_ARENA_ALIGN)))
uint8_t __waffle_fork_arena[WAFFLE_FORK_ARENA_BYTES];

static pid_t fail(int32_t rc) {
  errno = -rc;
  return -1;
}

#ifdef WAFFLE_THREADED_FORK
#define WAFFLE_WEAK_HIDDEN __attribute__((__weak__, __visibility__("hidden")))

// Optional internal lock providers are referenced weakly so minimal programs
// never pull unused libc members or archives (mman, syslog, locale, etc.).
extern WAFFLE_WEAK_HIDDEN volatile int __waffle_stdio_ofl_lock;
extern WAFFLE_WEAK_HIDDEN volatile int __waffle_syslog_lock;
extern WAFFLE_WEAK_HIDDEN volatile int __locale_lock;
extern WAFFLE_WEAK_HIDDEN volatile int __waffle_atexit_lock;
extern WAFFLE_WEAK_HIDDEN volatile int __waffle_at_quick_exit_lock;
extern WAFFLE_WEAK_HIDDEN volatile int __waffle_random_lock;
extern WAFFLE_WEAK_HIDDEN volatile int __waffle_tz_lock;
extern __attribute__((__weak__)) volatile int __wasilibc_cwd_lock;
extern WAFFLE_WEAK_HIDDEN volatile int __waffle_preopens_lock;
extern WAFFLE_WEAK_HIDDEN volatile int __waffle_mman_lock;
extern WAFFLE_WEAK_HIDDEN volatile int __waffle_sem_lock;

extern WAFFLE_WEAK_HIDDEN void __waffle_signal_atfork(int who);
extern WAFFLE_WEAK_HIDDEN void __pthread_key_atfork(int who);
extern WAFFLE_WEAK_HIDDEN void __waffle_tl_atfork(int who);
// pthread_kill names the child's leader as the image's main thread.
extern WAFFLE_WEAK_HIDDEN void __waffle_pthread_kill_atfork(pthread_t self);
// Frees the streams that threads of the parent held.
extern WAFFLE_WEAK_HIDDEN void __waffle_stdio_atfork(int tid);
hidden void __malloc_atfork(int who);

// Only the caller restored in the child takes this path. The ordinary
// secondary must still pass its result to libc, including after refusal.
static _Thread_local int restored_child;

// Stack frame address of the active fork() call on this thread, used to
// reject recursive fork() from prepare handlers without leaking state if a
// prepare handler escapes via longjmp.
static _Thread_local uintptr_t fork_guard_frame;

// The kernel refuses a fork during dispatch. Refuse before even the
// prepare callbacks: the interrupted code may own any of fork's locks.
// Keep just the outermost frame. A jump from a nested handler back into
// that handler must still leave fork disabled.
static _Thread_local uintptr_t handler_frame;

hidden void __waffle_fork_handler(void *frame, int entering) {
  uintptr_t address = (uintptr_t)frame;
  if (entering && !handler_frame) handler_frame = address;
  if (!entering && handler_frame == address) handler_frame = 0;
}

hidden void __waffle_fork_thread_return(void) {
  if (restored_child) _Exit(0);
  // An exiting prepare handler abandons this fork before reservation.
  // Cleanup handlers and TSD destructors may make their own fork calls.
  fork_guard_frame = 0;
}

hidden void __waffle_fork_on_longjmp(void *target_frame) {
  uintptr_t target = (uintptr_t)target_frame;
  if (handler_frame && target >= handler_frame) handler_frame = 0;
  if (fork_guard_frame && target >= fork_guard_frame)
    fork_guard_frame = 0;
}

// Acquire in this order, then release or reset in reverse. In particular,
// tzset may allocate while holding the timezone lock, so dlmalloc comes last.
static volatile int *const blocking_words[] = {
  &__locale_lock,
  &__waffle_atexit_lock,
  &__waffle_at_quick_exit_lock,
  &__waffle_random_lock,
  &__waffle_tz_lock,
  &__wasilibc_cwd_lock,
  &__waffle_preopens_lock,
  &__waffle_mman_lock,
  &__waffle_sem_lock,
};
static const size_t word_count = sizeof blocking_words / sizeof blocking_words[0];

static void lock_blocking_words(void) {
  for (size_t i = 0; i < word_count; i++) {
    if (blocking_words[i]) __lock(blocking_words[i]);
  }
}

static void unlock_blocking_words(void) {
  for (size_t i = word_count; i > 0; i--) {
    if (blocking_words[i - 1]) __unlock(blocking_words[i - 1]);
  }
}

static void reset_blocking_words(void) {
  for (size_t i = word_count; i > 0; i--) {
    if (blocking_words[i - 1]) a_store(blocking_words[i - 1], 0);
  }
}

__attribute__((__noinline__)) static int acquire_internal_locks(pthread_t self) {
  __fork_lock();
  __inhibit_ptc();
  // Stdio open-file list and syslog locks can be held across blocking stream
  // or console I/O; acquire them nonblocking so fork never deadlocks a peer.
  volatile int *ofl = &__waffle_stdio_ofl_lock;
  if (ofl && __trylock(ofl) != 0) {
    __release_ptc();
    __fork_unlock();
    return -EAGAIN;
  }
  volatile int *syslog = &__waffle_syslog_lock;
  if (syslog && __trylock(syslog) != 0) {
    if (ofl) __unlock(ofl);
    __release_ptc();
    __fork_unlock();
    return -EAGAIN;
  }
  lock_blocking_words();
  if (__waffle_signal_atfork) __waffle_signal_atfork(-1);
  if (__pthread_key_atfork) __pthread_key_atfork(-1);
  WEAK_LOCK(self->killlock);
  if (__waffle_tl_atfork) __waffle_tl_atfork(-1);
  __malloc_atfork(-1);
  return 0;
}

__attribute__((__noinline__)) static void release_internal_locks(pthread_t self) {
  __malloc_atfork(0);
  if (__waffle_tl_atfork) __waffle_tl_atfork(0);
  WEAK_UNLOCK(self->killlock);
  if (__pthread_key_atfork) __pthread_key_atfork(0);
  if (__waffle_signal_atfork) __waffle_signal_atfork(0);
  unlock_blocking_words();
  volatile int *syslog = &__waffle_syslog_lock;
  if (syslog) __unlock(syslog);
  volatile int *ofl = &__waffle_stdio_ofl_lock;
  if (ofl) __unlock(ofl);
  __release_ptc();
  __fork_unlock();
}

__attribute__((__noinline__)) static void reset_child_state(pthread_t self) {
  __malloc_atfork(1);
  if (__waffle_tl_atfork) {
    __waffle_tl_atfork(1);
  } else {
    a_store(&__thread_list_lock, 0);
    self->prev = self->next = self;
    if (!self->tid) self->tid = WASI_INITIAL_THREAD_TID;
    self->detach_state = DT_JOINABLE;
    self->result = 0;
    self->cancel = 0;
    self->timer_id = 0;
    self->killlock = 0;
    self->robust_list.head = &self->robust_list.head;
    self->robust_list.off = 0;
    self->robust_list.pending = 0;
    self->stdio_locks = 0;
    libc.threads_minus_1 = 0;
    libc.need_locks = 0;
  }
  if (__pthread_key_atfork) __pthread_key_atfork(1);
  if (__waffle_signal_atfork) __waffle_signal_atfork(1);
  if (__waffle_pthread_kill_atfork) __waffle_pthread_kill_atfork(self);
  reset_blocking_words();
  volatile int *syslog = &__waffle_syslog_lock;
  if (syslog) a_store(syslog, 0);
  if (__waffle_stdio_atfork) __waffle_stdio_atfork(self->tid);
  volatile int *ofl = &__waffle_stdio_ofl_lock;
  if (ofl) a_store(ofl, 0);
  __reset_ptc();
  __fork_reset();
}
#endif

pid_t fork(void) {
#ifdef WAFFLE_THREADED_FORK
  if (handler_frame) return fail(-ENOSYS);
  int frame_marker = 0;
  uintptr_t frame = (uintptr_t)&frame_marker;
  __asm__ volatile("" : : "r"(&frame_marker) : "memory");
  if (fork_guard_frame && frame < fork_guard_frame) {
    errno = EDEADLK;
    return -1;
  }
  fork_guard_frame = frame;
#endif
  const struct __atfork_funcs *handlers = __fork_prepare();

#ifdef WAFFLE_THREADED_FORK
  __waffle_rp_signal(0, RP_SIGNAL_CRITICAL_ENTER);
  pthread_t self = __pthread_self();
  int32_t rc = acquire_internal_locks(self);
  if (rc == 0) {
    rc = __waffle_rp_fork_reserve();
    if (rc >= 0) {
      if (__wafflify_suspend((int32_t)(uintptr_t)__waffle_fork_arena,
                             (int32_t)sizeof __waffle_fork_arena) != WAFFLIFY_RESUMED)
        __builtin_trap();
      rc = __waffle_rp_fork_resume();
    }
    if (rc == 0) {
      restored_child = 1;
      reset_child_state(self);
    } else {
      release_internal_locks(self);
    }
  }
  fork_guard_frame = 0;
#else
  int32_t rc = __waffle_rp_fork_reserve();
  if (rc < 0) {
    __fork_unlock();
    __fork_complete(handlers, 0);
    return fail(rc);
  }
  __waffle_rp_signal(0, RP_SIGNAL_CRITICAL_ENTER);
  if (__wafflify_suspend((int32_t)(uintptr_t)__waffle_fork_arena,
                         (int32_t)sizeof __waffle_fork_arena) != WAFFLIFY_RESUMED)
    __builtin_trap();
  rc = __waffle_rp_fork_resume();
  __fork_unlock();
#endif
  (void)__waffle_rp_signal(0, RP_SIGNAL_CRITICAL_EXIT_DISPATCH);
  __fork_complete(handlers, rc == 0);
  if (rc < 0)
    return fail(rc);
  return rc;
}

pid_t vfork(void) {
#ifdef WAFFLE_THREADED_FORK
  return fork();
#else
  // No handlers, locks or allocator state to put in order: the child has the
  // caller's memory itself, and the caller does not run beside it.
  // The kernel hears that it is a vfork before it is asked for room, because
  // this child needs no memory of its own.
  __waffle_rp_signal(0, RP_SIGNAL_CRITICAL_ENTER | RP_SIGNAL_FLAG_VFORK);
  unsigned count =
      __waffle_signal_save_actions ? __waffle_signal_save_actions(NULL) : 0;
  struct waffle_set_action actions[count + 1];
  if (count) __waffle_signal_save_actions(actions);
  uint64_t stack_drops = &__waffle_stack_drops ? __waffle_stack_drops : 0;
  int32_t rc = __waffle_rp_fork_reserve();
  if (rc >= 0) {
    if (__wafflify_suspend((int32_t)(uintptr_t)__waffle_fork_arena,
                           (int32_t)sizeof __waffle_fork_arena) != WAFFLIFY_RESUMED)
      __builtin_trap();
    rc = __waffle_rp_fork_resume();
  }
  // Before a signal can reach the parent.
  if (rc > 0 && __waffle_signal_restore_actions)
    __waffle_signal_restore_actions(actions, count);
  if (rc > 0 && &__waffle_stack_drops) __waffle_stack_drops = stack_drops;
  (void)__waffle_rp_signal(0, RP_SIGNAL_CRITICAL_EXIT_DISPATCH);
  return rc < 0 ? fail(rc) : rc;
#endif
}
