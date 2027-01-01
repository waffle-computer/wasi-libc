#include <stdlib.h>
#include <sysexits.h>
#include <wasi/api.h>

#ifdef __wasip1__
#include <wasi/command-args.h>
#else
#include <string.h>
#include <wasi/libc-environ.h>
#endif

#include <wasi/main_argc_argv.h>

// The user's `main` function, expecting arguments.
//
// A static link extracts this file from libc.a only when nothing else defines
// `__main_void`, that is, when the program's `main` takes arguments. The strong
// reference then extracts `__main_argc_argv` from an archive, as crt1's
// reference to `main` does on Linux. A link without one gets the weak fallback
// in `__main_argc_argv.c`, a separate member that archive search reaches only
// after every library named before libc.
//
// libc.so and webp2 keep a weak reference: libc.so so that the dynamic linker
// accepts a module without `main` (`WASM_SYM_BINDING_WEAK`), and webp2 because
// `__main_void` below returns early when no `main` is linked. See also the
// TODO comment on `__main_void` below.
#if WASILIBC_MAIN_ARGC_ARGV_WEAK_REFERENCE
__attribute__((__weak__))
#endif
int __main_argc_argv(int argc, char *argv[]);

// If the user's `main` function expects arguments, the compiler will rename
// it to `__main_argc_argv`, and this version will get linked in, which
// initializes the argument data and calls `__main_argc_argv`.
//
// TODO: Ideally this function would be defined in a crt*.o file and linked in
// as necessary by the Clang driver.  However, moving it to crt1-command.c
// breaks `--no-gc-sections`, so we'll probably need to create a new file
// (e.g. crt0.o or crtend.o) and teach Clang to use it when needed.
__attribute__((__weak__, nodebug)) int __main_void(void) {
#if defined(__wasip1__)
  char **argv = __wasilibc_command_argv();
  if (!argv)
    _Exit(__wasilibc_command_argc);
  // Call `__main_argc_argv` with the arguments!
  return __main_argc_argv(__wasilibc_command_argc, argv);
#elif defined(__wasip2__) || defined(__wasip3__)
#ifdef __wasip2__
  typedef wasip2_list_string_t list_string_t;
  typedef wasip2_string_t string_t;
#define list_string_free wasip2_list_string_free
#else
  typedef wasip3_list_string_t list_string_t;
  typedef wasip3_string_t string_t;
#define list_string_free wasip3_list_string_free
#endif

  list_string_t argument_list;

  environment_get_arguments(&argument_list);

  // Add 1 for the NULL pointer to mark the end, and check for overflow.
  size_t argc = argument_list.len;
  size_t num_ptrs = argc + 1;
  if (num_ptrs == 0) {
    list_string_free(&argument_list);
    _Exit(EX_SOFTWARE);
  }

  // Allocate memory for the array of pointers. This uses `calloc` both to
  // handle overflow and to initialize the NULL pointer at the end.
  char **argv = calloc(num_ptrs, sizeof(char *));
  if (argv == NULL) {
    list_string_free(&argument_list);
    _Exit(EX_SOFTWARE);
  }

  // Copy the arguments
  for (size_t i = 0; i < argc; i++) {
    string_t wasi_string = argument_list.ptr[i];
    size_t len = wasi_string.len;
    argv[i] = malloc(len + 1);
    if (!argv[i]) {
      list_string_free(&argument_list);
      _Exit(EX_SOFTWARE);
    }
    memcpy(argv[i], wasi_string.ptr, len);
    argv[i][len] = '\0';
  }

  // Free the WASI argument list
  list_string_free(&argument_list);

  // Call `__main_argc_argv` with the arguments!
  return __main_argc_argv(argc, argv);
#elif defined(__webp2__)
  // See comments in crt1-reactor.c.
  if (!__main_argc_argv) {
    return 0;
  }
  static char *argv[] = {"./this.program", NULL};
  return __main_argc_argv(1, argv);
#else
#error "Unknown WASI version"
#endif
}
