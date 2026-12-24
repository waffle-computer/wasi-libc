// The files that execvp tries and the error it ends with, as on Linux. Wasmtime has no
// processes, so the stand-in kernel refuses each file, by the name of its directory.
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wasi/waffle_start.h>

static char tried[PATH_MAX * 3];
static int allocations;

void *__real_malloc(size_t size);
void *__wrap_malloc(size_t size) {
  allocations++;
  return __real_malloc(size);
}

int32_t __wrap___waffle_rp_exec(const struct waffle_exec *request, uint32_t size) {
  const char *path = request->path;
  assert(size == sizeof *request && request->envp == environ);
  strcat(strcat(tried, path), " ");
  if (!strncmp(path, "file/", 5)) return -ENOTDIR;
  if (!strncmp(path, "denied/", 7)) return -EACCES;
  if (!strncmp(path, "broken/", 7)) return -ENOEXEC;
  return -ENOENT;
}

static void tries(const char *search, const char *name, const char *files, int error) {
  char *argv[] = {"tool", NULL};
  assert((search ? setenv("PATH", search, 1) : unsetenv("PATH")) == 0);
  tried[0] = 0;
  allocations = 0;
  errno = 0;
  assert(execvp(name, argv) == -1);
  if (strcmp(tried, files) || errno != error || allocations) {
    printf("PATH=%s: tried %s, error %d, %d allocations\n", search ? search : "(none)", tried, errno, allocations);
    exit(1);
  }
}

int main(void) {
  tries("file", "tool", "file/tool ", ENOTDIR);
  tries("file:none", "tool", "file/tool none/tool ", ENOENT);
  tries("none:file", "tool", "none/tool file/tool ", ENOTDIR);
  tries("denied:none:file", "tool", "denied/tool none/tool file/tool ", EACCES);
  tries("none:broken:denied", "tool", "none/tool broken/tool ", ENOEXEC);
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
  puts("exec path ok");
  return 0;
}
