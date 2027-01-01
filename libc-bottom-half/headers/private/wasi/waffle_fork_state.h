#ifndef __wasi_waffle_fork_state_h
#define __wasi_waffle_fork_state_h

#include <stdint.h>

// The steps around the copy of the memory in a program with threads, in the
// order in which a fork takes them. waffle-fork-state.c defines them.

struct __atfork_funcs;

enum waffle_fork_side { WAFFLE_FORK_PARENT, WAFFLE_FORK_CHILD };

#define __WAFFLE_FORK_STATE __attribute__((__visibility__("hidden")))

// Runs the prepare handlers and defers signals. Returns 0, or -ENOSYS in a
// signal handler and -EDEADLK in a prepare handler, both before anything ran.
__WAFFLE_FORK_STATE int32_t
__waffle_fork_begin(const struct __atfork_funcs **handlers);

// Takes every lock of libc. Returns 0, or -EAGAIN with none of them held when
// another thread has the open-file list or the lock of syslog, or is changing a
// shared mapping or is inside mremap for a private one.
__WAFFLE_FORK_STATE int32_t __waffle_fork_take_locks(void);

// Gives the locks back in the parent. In the child it resets them together
// with the thread list.
__WAFFLE_FORK_STATE void __waffle_fork_drop_locks(enum waffle_fork_side side);

// Ends the deferral of signals and runs the parent or child handlers.
__WAFFLE_FORK_STATE void
__waffle_fork_end(const struct __atfork_funcs *handlers,
                  enum waffle_fork_side side);

#undef __WAFFLE_FORK_STATE

#endif
