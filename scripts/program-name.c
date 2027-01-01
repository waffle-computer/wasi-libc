// The program's name and <err.h>, as the same file finds them on Linux.
#define _GNU_SOURCE
#include <err.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

extern char *__progname, *__progname_full;

#ifdef FAKE_ARGS
// The host of a program without arguments, or one that fails.
#include <wasi/api.h>
__wasi_errno_t __wrap___wasi_args_sizes_get(__wasi_size_t *count, __wasi_size_t *bytes) {
  *count = *bytes = 0;
  return FAKE_ARGS;
}
__wasi_errno_t __wrap___wasi_args_get(uint8_t **argv, uint8_t *bytes) { return FAKE_ARGS; }
#endif

static char *early_name;

__attribute__((constructor)) static void early(void) {
  early_name = program_invocation_name;
  printf("constructor: [%s] [%s]\n", program_invocation_name, program_invocation_short_name);
  fflush(stdout);  // Without arguments from the host the program ends with _Exit before main.
}

static void names(char *argv0) {
  printf("main: [%s] [%s]\n", program_invocation_name, program_invocation_short_name);
  printf("one string: %d %d %d %d\n", program_invocation_name == early_name,
         !argv0 || program_invocation_name == argv0, __progname_full == program_invocation_name,
         __progname == program_invocation_short_name);
}

static void valist(const char *mode, const char *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  if (!strcmp(mode, "vwarn")) vwarn(fmt, args);
  if (!strcmp(mode, "vwarnx")) vwarnx(fmt, args);
  if (!strcmp(mode, "verr")) verr(4, fmt, args);
  if (!strcmp(mode, "verrx")) verrx(5, fmt, args);
  va_end(args);
}

static void *report(void *arg) {
  const char *mode = arg;
  static const wchar_t no_character[] = {0x7fffffff, 0};
  errno = ENOENT;
  if (!strcmp(mode, "warn")) warn("item %d", 7);
  if (!strcmp(mode, "warnx")) warnx("item %d", 7);
  if (!strcmp(mode, "err")) err(3, "item %d", 7);
  if (!strcmp(mode, "errx")) errx(6, "item %d", 7);
  if (!strcmp(mode, "warn-null")) warn(NULL);
  if (!strcmp(mode, "warnx-null")) warnx(NULL);
  if (!strcmp(mode, "err-null")) err(3, NULL);
  if (!strcmp(mode, "errx-null")) errx(3, NULL);
  // The message itself fails with EILSEQ. The text is still that of ENOENT.
  if (!strcmp(mode, "warn-errno")) warn("%ls", no_character);
  valist(mode, "item %d", 7);
  if (strcmp(mode, "closed")) return NULL;
  close(STDERR_FILENO);
  warn("item %d", 7);
  warnx("item %d", 7);
  puts("still here");
  err(3, "item %d", 7);
}

static void finished(void) { puts("finished"); }

static int descending(const void *a, const void *b, void *sign) {
  return (*(const int *)a - *(const int *)b) * *(int *)sign;
}

static void declarations(void) {
  int values[] = {2, 3, 1}, sign = -1;
  qsort_r(values, 3, sizeof *values, descending, &sign);
  printf("%d %d %d\n", values[0], values[1], values[2]);
  struct utsname system;
  char domain[sizeof system.domainname];
  uname(&system);
  if (getdomainname(domain, sizeof domain)) err(9, "getdomainname");
  puts(strcmp(domain, system.domainname) ? "another domain" : "the domain of uname");
}

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IONBF, 0);
  names(argv[0]);
  if (argc < 2) return 0;
  atexit(finished);
  if (!strcmp(argv[1], "declarations")) declarations();
#ifdef _REENTRANT
  pthread_t thread;
  if (pthread_create(&thread, NULL, report, argv[1])) return 99;
  pthread_join(thread, NULL);
#else
  report(argv[1]);
#endif
  return 0;
}
