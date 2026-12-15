// Opt-in startup object for Preview 1 commands defining 3-argument
// main(int argc, char *argv[], char *envp[]).
//
// Clang renames 0- and 2-argument main() to __main_void / __main_argc_argv,
// whereas a 3-argument main keeps the symbol name `main`. Link this object at
// the final command link (never during configure probes, 0/2-arg command links,
// or reactor links) so __main_void's call to __main_argc_argv forwards to
// main(argc, argv, environ).
#if !defined(__wasip1__)
#error "waffle-main-envp.c is only built for WASI preview 1"
#endif

extern char **environ;
extern int main(int argc, char *argv[], char *envp[]);

int __main_argc_argv(int argc, char *argv[]) {
  return main(argc, argv, environ);
}
