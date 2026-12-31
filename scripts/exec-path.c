// The files that execvp tries, what it gives the shell for a file that the kernel can't start, and
// the error it ends with, as in glibc. Wasmtime has no processes, so the stand-in kernel refuses
// each file, by the name of its directory.
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <limits.h>
#ifdef ON_THREAD
#include <pthread.h>
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wasi/waffle_start.h>

static char tried[PATH_MAX * 3];
static int allocations;
// What the kernel says about /bin/sh, and the arguments that it saw.
static int shell_error = ENOENT;
static char shell_arguments[PATH_MAX];
static size_t shell_count;
static char *const *environment;

// 40 kB and 400 kB of pointers. The stack of the main thread, and that of other threads, has 64 KiB.
enum { FITS = 10000, MANY = 100000 };

void *__real_malloc(size_t size);
void *__wrap_malloc(size_t size) {
  allocations++;
  return __real_malloc(size);
}

int32_t __wrap___waffle_rp_exec(const struct waffle_exec *request, uint32_t size) {
  const char *path = request->path;
  assert(size == sizeof *request && request->envp == environment);
  strcat(strcat(tried, path), " ");
  if (!strcmp(path, "/bin/sh")) {
    shell_arguments[0] = 0;
    for (shell_count = 0; request->argv[shell_count]; shell_count++) {
      if (shell_count < 8) strcat(strcat(shell_arguments, request->argv[shell_count]), "|");
    }
    return -shell_error;
  }
  if (!strncmp(path, "file/", 5)) return -ENOTDIR;
  if (!strncmp(path, "denied/", 7)) return -EACCES;
  if (!strncmp(path, "broken/", 7)) return -ENOEXEC;
  return -ENOENT;
}

#ifdef ON_THREAD
int32_t __wrap___waffle_rp_thread_exit(void) { return 0; }
int32_t __wrap___waffle_runtime_signal(int32_t signal, int32_t mode) { return 0; }
#endif

static void tries(const char *search, const char *name, const char *files, int error) {
  char *argv[] = {"tool", NULL};
  assert((search ? setenv("PATH", search, 1) : unsetenv("PATH")) == 0);
  tried[0] = 0;
  allocations = 0;
  environment = environ;
  errno = 0;
  assert(execvp(name, argv) == -1);
  if (strcmp(tried, files) || errno != error || allocations) {
    printf("PATH=%s: tried %s, error %d, %d allocations\n", search ? search : "(none)", tried, errno, allocations);
    exit(1);
  }
}

static void gives_shell(char *const argv[], const char *arguments) {
  static char *const other[] = {"A=b", NULL};
  environment = other;
  tried[0] = 0;
  assert(setenv("PATH", "none:broken", 1) == 0);
  assert(execvpe("tool", argv, other) == -1 && errno == ENOENT);
  assert(!strcmp(tried, "none/tool broken/tool /bin/sh "));
  assert(!strcmp(shell_arguments, arguments));
}

// The list is copied to the stack. One that doesn't fit is refused before it is copied.
static void passes(size_t count, int error) {
  static char *argv[MANY + 1];
  for (size_t i = 0; i < count; i++) argv[i] = "x";
  argv[count] = NULL;
  tried[0] = 0;
  shell_count = 0;
  environment = environ;
  allocations = 0;
  assert(execvp("broken/tool", argv) == -1 && errno == error && !allocations);
  assert(shell_count == (error == E2BIG ? 0 : count + 1));
  // execve and execv never ask the shell.
  tried[0] = 0;
  assert(execve("broken/tool", argv, environ) == -1 && errno == ENOEXEC);
  assert(execv("broken/tool", argv) == -1 && errno == ENOEXEC);
  assert(!strcmp(tried, "broken/tool broken/tool "));
}

static void *long_lists(void *nothing) {
  shell_error = EPERM;
  passes(FITS, EPERM);
  passes(MANY, E2BIG);
  shell_error = ENOENT;
  return nothing;
}

int main(void) {
  tries("file", "tool", "file/tool ", ENOTDIR);
  tries("file:none", "tool", "file/tool none/tool ", ENOENT);
  tries("none:file", "tool", "none/tool file/tool ", ENOTDIR);
  tries("denied:none:file", "tool", "denied/tool none/tool file/tool ", EACCES);
  // Without a shell the search goes on, and a shell that can't start ends it.
  tries("none:broken", "tool", "none/tool broken/tool /bin/sh ", ENOENT);
  tries("none:broken:denied", "tool", "none/tool broken/tool /bin/sh denied/tool ", EACCES);
  tries("none", "broken/tool", "broken/tool /bin/sh ", ENOENT);
  shell_error = EACCES;
  tries("broken:none", "tool", "broken/tool /bin/sh none/tool ", EACCES);
  shell_error = ENOEXEC;
  tries("none:broken:denied", "tool", "none/tool broken/tool /bin/sh ", ENOEXEC);
  tries("none", "broken/tool", "broken/tool /bin/sh ", ENOEXEC);
  shell_error = ENOENT;
  tries("slash/::last", "tool", "slash/tool tool last/tool ", ENOENT);
  tries("", "tool", "tool ", ENOENT);
  tries(NULL, "tool", "/bin/tool /usr/bin/tool ", ENOENT);
  tries("none", "file/tool", "file/tool ", ENOTDIR);
  tries("none", "", "", ENOENT);

  static char name[NAME_MAX + 2], longest[PATH_MAX + 8];
  memset(name, 'n', NAME_MAX + 1);
  tries("none", name, "", ENAMETOOLONG);
  // A directory that is too long for a path is passed over.
  memset(longest, 'd', PATH_MAX);
  strcpy(longest + PATH_MAX, ":file");
  tries(longest, "tool", "file/tool ", ENOTDIR);

  gives_shell((char *[]){"any name", "one", "", "-c", NULL}, "/bin/sh|broken/tool|one||-c|");
  gives_shell((char *[]){"any name", NULL}, "/bin/sh|broken/tool|");
  gives_shell((char *[]){NULL}, "/bin/sh|broken/tool|");
  environment = environ;
  assert(execlp("tool", "any name", "one", NULL) == -1);
  assert(!strcmp(shell_arguments, "/bin/sh|broken/tool|one|"));

  long_lists(NULL);
#ifdef ON_THREAD
  pthread_t thread;
  assert(pthread_create(&thread, NULL, long_lists, NULL) == 0);
  assert(pthread_join(thread, NULL) == 0);
#endif
  puts("exec path ok");
  return 0;
}
