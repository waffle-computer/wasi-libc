#ifndef __wasi_main_argc_argv_h
#define __wasi_main_argc_argv_h

// Whether `__main_void.c` references `__main_argc_argv` weakly. libc.so (built
// with -fPIC) must load in a module that has no `main`, and webp2's
// `__main_void` tests the reference for null. Every other build references it
// strongly and gets the fallback definition in `__main_argc_argv.c`.
#if defined(__PIC__) || defined(__webp2__)
#define WASILIBC_MAIN_ARGC_ARGV_WEAK_REFERENCE 1
#else
#define WASILIBC_MAIN_ARGC_ARGV_WEAK_REFERENCE 0
#endif

#endif
