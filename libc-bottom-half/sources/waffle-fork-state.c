// What a program with threads does before and after its memory is copied for a
// child. fork() in waffle-continuation-fork.o and __waffle_fork_call() share it.

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <wasi/api.h>
#include <wasi/waffle_fork_state.h>
#include <wasi/waffle_signal_modes.h>

#include "libc.h"
#include "pthread_impl.h"

__attribute__((__import_module__("runtime_proc"), __import_name__("signal")))
extern int32_t __waffle_rp_signal(int32_t signal, int32_t mode);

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
extern WAFFLE_WEAK_HIDDEN unsigned __waffle_mman_pending;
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

// Stack frame address of the active fork on this thread, used to reject
// a recursive one from prepare handlers without leaking state if a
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

// The list lock keeps away new changes of shared mappings and any mremap. A
// thread already past it can have changed the kernel's rows or taken a request
// off the list, and the child would have nobody to record the rest.
static int mapping_changes(void) {
  return &__waffle_mman_pending && __waffle_mman_pending;
}

int32_t __waffle_fork_take_locks(void) {
  pthread_t self = __pthread_self();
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
  if (mapping_changes()) {
    unlock_blocking_words();
    if (syslog) __unlock(syslog);
    if (ofl) __unlock(ofl);
    __release_ptc();
    __fork_unlock();
    return -EAGAIN;
  }
  if (__waffle_signal_atfork) __waffle_signal_atfork(-1);
  if (__pthread_key_atfork) __pthread_key_atfork(-1);
  WEAK_LOCK(self->killlock);
  if (__waffle_tl_atfork) __waffle_tl_atfork(-1);
  __malloc_atfork(-1);
  return 0;
}

static void release_internal_locks(pthread_t self) {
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

static void reset_child_state(pthread_t self) {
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

int32_t __waffle_fork_begin(const struct __atfork_funcs **handlers) {
  if (handler_frame)
    return -ENOSYS;
  int frame_marker = 0;
  uintptr_t frame = (uintptr_t)&frame_marker;
  __asm__ volatile("" : : "r"(&frame_marker) : "memory");
  if (fork_guard_frame && frame < fork_guard_frame)
    return -EDEADLK;
  fork_guard_frame = frame;
  *handlers = __fork_prepare();
  __waffle_rp_signal(0, RP_SIGNAL_CRITICAL_ENTER);
  return 0;
}

void __waffle_fork_drop_locks(enum waffle_fork_side side) {
  pthread_t self = __pthread_self();
  if (side == WAFFLE_FORK_PARENT) {
    release_internal_locks(self);
    return;
  }
  restored_child = 1;
  reset_child_state(self);
}

void __waffle_fork_end(const struct __atfork_funcs *handlers,
                       enum waffle_fork_side side) {
  fork_guard_frame = 0;
  (void)__waffle_rp_signal(0, RP_SIGNAL_CRITICAL_EXIT_DISPATCH);
  __fork_complete(handlers, side == WAFFLE_FORK_CHILD);
}
