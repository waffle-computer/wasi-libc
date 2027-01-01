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
#include <wasi/waffle_fork_state.h>
#else
#include <wasi/waffle_vfork.h>
#endif

#define RUNTIME_PROC(name) \
  __attribute__((__import_module__("runtime_proc"), __import_name__(name)))

RUNTIME_PROC("fork_reserve") extern int32_t __waffle_rp_fork_reserve(void);
RUNTIME_PROC("fork_resume") extern int32_t __waffle_rp_fork_resume(void);
#ifndef WAFFLE_THREADED_FORK
RUNTIME_PROC("signal") extern int32_t __waffle_rp_signal(int32_t signal, int32_t mode);
#endif

__attribute__((__visibility__("hidden"), __aligned__(WAFFLE_FORK_ARENA_ALIGN)))
uint8_t __waffle_fork_arena[WAFFLE_FORK_ARENA_BYTES];

static pid_t fail(int32_t rc) {
  errno = -rc;
  return -1;
}

#ifdef WAFFLE_THREADED_FORK
pid_t fork(void) {
  const struct __atfork_funcs *handlers;
  int32_t rc = __waffle_fork_begin(&handlers);
  if (rc < 0)
    return fail(rc);
  rc = __waffle_fork_take_locks();
  if (rc < 0) {
    __waffle_fork_end(handlers, WAFFLE_FORK_PARENT);
    return fail(rc);
  }
  rc = __waffle_rp_fork_reserve();
  if (rc >= 0) {
    if (__wafflify_suspend((int32_t)(uintptr_t)__waffle_fork_arena,
                           (int32_t)sizeof __waffle_fork_arena) != WAFFLIFY_RESUMED)
      __builtin_trap();
    rc = __waffle_rp_fork_resume();
  }
  enum waffle_fork_side side = rc == 0 ? WAFFLE_FORK_CHILD : WAFFLE_FORK_PARENT;
  __waffle_fork_drop_locks(side);
  __waffle_fork_end(handlers, side);
  return rc < 0 ? fail(rc) : rc;
}
#else
pid_t fork(void) {
  const struct __atfork_funcs *handlers = __fork_prepare();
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
  (void)__waffle_rp_signal(0, RP_SIGNAL_CRITICAL_EXIT_DISPATCH);
  __fork_complete(handlers, rc == 0);
  if (rc < 0)
    return fail(rc);
  return rc;
}
#endif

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
