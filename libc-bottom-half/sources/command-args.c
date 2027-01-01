#include <stdlib.h>
#include <sysexits.h>
#include <wasi/api.h>
#include <wasi/command-args.h>

size_t __wasilibc_command_argc;

static char **fail(int status) {
  __wasilibc_command_argc = status;
  return NULL;
}

char **__wasilibc_load_argv(void) {
  __wasi_errno_t err;

  // Get the sizes of the arrays we'll have to create to copy in the args.
  size_t argv_buf_size;
  err = __wasi_args_sizes_get(&__wasilibc_command_argc, &argv_buf_size);
  if (err != __WASI_ERRNO_SUCCESS) {
    return fail(EX_OSERR);
  }

  // Add 1 for the NULL pointer to mark the end, and check for overflow.
  size_t num_ptrs = __wasilibc_command_argc + 1;
  if (num_ptrs == 0) {
    return fail(EX_SOFTWARE);
  }

  // Allocate memory for storing the argument chars.
  char *argv_buf = malloc(argv_buf_size);
  if (argv_buf == NULL) {
    return fail(EX_SOFTWARE);
  }

  // Allocate memory for the array of pointers. This uses `calloc` both to
  // handle overflow and to initialize the NULL pointer at the end.
  char **argv = calloc(num_ptrs, sizeof(char *));
  if (argv == NULL) {
    free(argv_buf);
    return fail(EX_SOFTWARE);
  }

  // Fill the argument chars, and the argv array with pointers into those chars.
  // TODO: Remove the casts on `argv_ptrs` and `argv_buf` once the witx is
  // updated with char8 support.
  err = __wasi_args_get((uint8_t **)argv, (uint8_t *)argv_buf);
  if (err != __WASI_ERRNO_SUCCESS) {
    free(argv_buf);
    free(argv);
    return fail(EX_OSERR);
  }

  return argv;
}

// A program that uses its name gets the one in progname.c, which loads them only once. This file
// stands before that one in libc.a, so any other program finds this one first.
weak_alias(__wasilibc_load_argv, __wasilibc_command_argv);
