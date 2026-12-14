#include <stdlib.h>

// Defined in waffle-abort.c. A Waffle command, which links waffle-process.o,
// or a fork-profile binary, which links waffle-fork.o, gets abort's SIGABRT
// semantics without pulling waffle-signal-dispatch.o.
// A stock link keeps no runtime_proc import, and abort traps.
extern void __waffle_abort(void) __attribute__((__weak__));

void abort(void) {
  if (__waffle_abort) __waffle_abort();
  // wasm has no other way to halt the program.
  __builtin_trap();
}
