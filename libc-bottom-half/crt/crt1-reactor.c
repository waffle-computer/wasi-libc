#if defined(_REENTRANT)
#include <stdatomic.h>
#endif

#ifdef __wasip1__
#include <wasi/command-args.h>

// A reactor has no command line. This one wins over libc.a's, which reads the arguments.
void __wasilibc_init_progname(void) {}
#endif

extern void __wasm_call_ctors(void);

#include "wasip3_symbol_references.h"

__attribute__((export_name("_initialize"))) void _initialize(void) {
#if defined(_REENTRANT)
  static volatile atomic_int initialized = 0;
  int expected = 0;
  if (!atomic_compare_exchange_strong(&initialized, &expected, 1)) {
    __builtin_trap();
  }
#else
  static volatile int initialized = 0;
  if (initialized != 0) {
    __builtin_trap();
  }
  initialized = 1;
#endif

  // The linker synthesizes this to call constructors.
  __wasm_call_ctors();
}
