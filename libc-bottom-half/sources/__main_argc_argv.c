#include <wasi/main_argc_argv.h>

#if !WASILIBC_MAIN_ARGC_ARGV_WEAK_REFERENCE
// The fallback for a command that defines no `main`, in its own libc.a member.
// `__main_void.c` references `__main_argc_argv` strongly, so the linker takes
// the program's definition from an object or from any archive named before
// libc, and reaches this member only when there is none. It traps, as the call
// through an undefined weak reference did before.
//
// The weak binding lets the program's definition win when libc.a is linked
// whole, under --whole-archive.
__attribute__((__weak__, nodebug)) int __main_argc_argv(int argc,
                                                        char *argv[]) {
  (void)argc;
  (void)argv;
  __builtin_trap();
}
#endif
