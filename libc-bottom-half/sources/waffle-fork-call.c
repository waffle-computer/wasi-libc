// __waffle_fork_call(): a fork for programs with threads whose child starts as
// a call. The kernel copies the memory and enters the copy through
// wasi_thread_start, so nothing has to capture and restore the call stack.

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <wasi/libc.h>
#include <wasi/waffle_fork_call.h>
#include <wasi/waffle_fork_state.h>

#include "pthread_impl.h"
#include "wasi_start_args.h"

__attribute__((__import_module__("runtime_proc"), __import_name__("fork_call")))
extern int32_t __waffle_rp_fork_call(const struct start_args *record);

// The kernel starts the child through this export. The reference links it into
// a program that creates no thread.
void wasi_thread_start(int tid, void *args);
hidden void (*const __waffle_fork_call_entry)(int, void *) = wasi_thread_start;

#define LOCK_PAUSE_NS 1000000L
#define LOCK_PAUSES 1000

struct fork_call {
  struct start_args start;
  const struct __atfork_funcs *handlers;
  int tid;
  int (*child)(void *);
  void *argument;
};

static void *run_child(void *p) {
  const struct fork_call *call = p;
  // wasi_thread_start stored the number of its new thread.
  a_store(&__pthread_self()->tid, call->tid);
  __waffle_fork_drop_locks(WAFFLE_FORK_CHILD);
  __waffle_fork_end(call->handlers, WAFFLE_FORK_CHILD);
  _exit(call->child(call->argument));
}

static inline void *stack_pointer(void) {
  void *sp;
  __asm__(".globaltype __stack_pointer, i32\n"
          "global.get __stack_pointer\n"
          "local.set %0\n"
          : "=r"(sp));
  return sp;
}

// Not a cancellation point, unlike nanosleep.
static void pause_for_locks(void) {
  volatile int never_woken = 0;
  const struct timespec pause = {.tv_nsec = LOCK_PAUSE_NS};
  __wasilibc_futex_wait(&never_woken, 0, CLOCK_MONOTONIC, &pause, 0);
}

// fflush(NULL) can hold the open-file list for as long as a stream blocks, so
// the pauses have an end. The holder may need any other lock to get there, and
// may run only while this thread sleeps.
//
// The pauses are counted, not timed. Each try first waits for the copy that
// another caller is making, and a copy holds up the threads that pause, so a
// clock would count the copies too.
static int32_t wait_for_locks(void) {
  int32_t rc = __waffle_fork_take_locks();
  for (int pauses = 0; rc < 0 && pauses < LOCK_PAUSES; pauses++) {
    pause_for_locks();
    rc = __waffle_fork_take_locks();
  }
  return rc;
}

static int32_t start_child(struct fork_call *call) {
  int32_t rc = wait_for_locks();
  if (rc < 0)
    return rc;
  rc = __waffle_rp_fork_call(&call->start);
  __waffle_fork_drop_locks(WAFFLE_FORK_PARENT);
  return rc;
}

pid_t __waffle_fork_call(int (*child)(void *), void *argument) {
  struct fork_call call = {
      // The child's frames go below this one, which it still reads.
      .start = {.stack = stack_pointer(),
                .tls_base = __builtin_wasm_tls_base(),
                .start_func = run_child,
                .start_arg = &call},
      .tid = __pthread_self()->tid,
      .child = child,
      .argument = argument,
  };
  int32_t rc = __waffle_fork_begin(&call.handlers);
  if (rc == 0) {
    rc = start_child(&call);
    __waffle_fork_end(call.handlers, WAFFLE_FORK_PARENT);
  }
  if (rc < 0) {
    errno = -rc;
    return -1;
  }
  return rc;
}
