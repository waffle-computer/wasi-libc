// Waffle's SIGABRT implementation for abort().
//
// Kept in its own archive member so Waffle commands (waffle-process.o) and
// fork-profile binaries (waffle-fork.o) can resolve abort()'s weak hook without
// pulling waffle-signal.o or the exported __waffle_signal_dispatch thunk.

#include <signal.h>
#include <wasi/waffle_fork.h>
#include <wasi/waffle_signal_modes.h>

#define WAFFLE_IMPORT(name) \
  __attribute__((__import_module__("runtime_proc"), __import_name__(#name)))

WAFFLE_IMPORT(signal) int __waffle_runtime_signal(int signal, int mode);

static void check_fork_landing(int rc) {
  if (rc > 0 && __waffle_fork_longjmp) __waffle_fork_longjmp();
}

// Raise SIGABRT so an installed handler runs (on the main thread; the host
// discards it on any other thread), then end the process by SIGABRT. ABORT
// reads no handler, disposition or mask, so a handler that returns, an ignored
// SIGABRT or a blocked one cannot keep the process alive, and abort() never
// writes the action table. In a Phase 1 fork child both calls can report a
// pending landing, which returns to the parent's fork().
void __waffle_abort(void) {
  check_fork_landing(__waffle_runtime_signal(SIGABRT, RP_SIGNAL_RAISE));
  check_fork_landing(__waffle_runtime_signal(SIGABRT, RP_SIGNAL_ABORT));
}
