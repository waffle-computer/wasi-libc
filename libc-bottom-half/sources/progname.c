#include <errno.h>
#include <wasi/command-args.h>

// glibc's answer while there is no name: a reactor has no command line.
static char no_name[] = "";
char *__progname = no_name, *__progname_full = no_name;
weak_alias(__progname, program_invocation_short_name);
weak_alias(__progname_full, program_invocation_name);

// Loaded once, so that a change to argv[0] changes the name too, as on Linux. After a failure `main`
// tries again: a program's own malloc may work only after its constructors.
__attribute__((noinline)) char **__wasilibc_command_argv(void) {
  static char **argv;
  if (argv)
    return argv;
  argv = __wasilibc_load_argv();
  if (!argv || !argv[0])
    return argv;
  __progname = __progname_full = argv[0];
  for (char *p = argv[0]; *p; ++p)
    if (*p == '/')
      __progname = p + 1;
  return argv;
}

// crt1-reactor.o has an empty one, which keeps the arguments out of a reactor.
weak void __wasilibc_init_progname(void) {
  if (!__wasilibc_command_argv())
    errno = 0; // A program starts with 0, also after a failed malloc.
}

// Only a program that uses one of the names links this file. It runs before the environment (50)
// and the constructors of the program (101 and above).
__attribute__((constructor(48))) static void init(void) {
  __wasilibc_init_progname();
}
