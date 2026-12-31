#ifndef __wasi_command_args_h
#define __wasi_command_args_h

#include <features.h>

// Reads the arguments of a command from the host, or exits when that fails. Every call makes a new
// copy.
hidden char **__wasilibc_load_argv(void);

// The arguments for `main`. The same as `__wasilibc_load_argv`, unless the program uses its name:
// then `argv[0]` and the name are one string.
hidden char **__wasilibc_command_argv(void);

// How many there are, once one of the two has returned.
extern hidden int __wasilibc_command_argc;

// Sets the program's name before any constructor of the program runs.
hidden void __wasilibc_init_progname(void);

#endif
