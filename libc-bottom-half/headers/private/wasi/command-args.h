#ifndef __wasi_command_args_h
#define __wasi_command_args_h

#include <features.h>
#include <stddef.h>

// Reads the arguments of a command from the host. Every call makes a new copy. Returns null when it
// can't: `main` must not run then, but a program that only wants its name can go on.
hidden char **__wasilibc_load_argv(void);

// The arguments for `main`. The same as `__wasilibc_load_argv`, unless the program uses its name:
// then `argv[0]` and the name are one string.
hidden char **__wasilibc_command_argv(void);

// How many arguments the last of these calls gave, or the exit code for `main` when it gave null.
extern hidden size_t __wasilibc_command_argc;

// Sets the program's name before any constructor of the program runs.
hidden void __wasilibc_init_progname(void);

#endif
