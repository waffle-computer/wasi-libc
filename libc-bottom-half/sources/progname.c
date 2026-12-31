#include <errno.h>
#include <wasi/command-args.h>

// glibc's answer while there is no name: a reactor has no command line.
static char no_name[] = "";
char *__progname = no_name, *__progname_full = no_name;
weak_alias(__progname, program_invocation_short_name);
weak_alias(__progname_full, program_invocation_name);

// Loaded once if it can be, so that a change to argv[0] changes the name too, as on Linux.
char **__wasilibc_command_argv(void) {
  static char **argv;
  if (!argv)
    argv = __wasilibc_load_argv();
  return argv;
}

// crt1-reactor.o has an empty one, which keeps the arguments out of a reactor.
weak void __wasilibc_init_progname(void) {
  char **argv = __wasilibc_command_argv();
  if (!argv) {
    errno = 0; // A program starts with 0, also after a failed malloc.
    return;
  }
  char *name = argv[0];
  if (!name)
    return;
  __progname = __progname_full = name;
  for (char *p = name; *p; ++p)
    if (*p == '/')
      __progname = p + 1;
}

// Only a program that uses one of the names links this file. It runs before the environment (50)
// and the constructors of the program (101 and above).
__attribute__((constructor(48))) static void init(void) {
  __wasilibc_init_progname();
}
