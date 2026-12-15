#include <stdlib.h>
#include <wasi/webp2_stdio.h>

// Defined in waffle-abort.c. A Waffle command, which links waffle-process.o,
// or a fork-profile binary, which links waffle-fork.o, gets abort's SIGABRT
// semantics without pulling waffle-signal-dispatch.o.
// A stock link keeps no runtime_proc import, and abort traps.
extern void __waffle_abort(void) __attribute__((__weak__));

void abort(void) {
  if (__waffle_abort) __waffle_abort();
#ifdef __webp2__
  __wasilibc_webp2_flush_and_close_stdio(/*also_musl=*/true);
#endif
  __builtin_trap();
}
