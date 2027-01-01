// readdir and scandir give whole names, and a record of readdir can be copied as a struct dirent. One
// of scandir is only as long as its name, on Linux too. Linux prints the same: cc scripts/dirent.c.
//
// With -DFAKE_HOST a wrapped fd_readdir gives the names, and some are longer than any on Linux.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <malloc.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

_Static_assert(sizeof(((struct dirent *)0)->d_name) == NAME_MAX + 1, "d_name");

#ifdef FAKE_HOST
#include <wasi/api.h>
_Static_assert(offsetof(struct dirent, d_ino) == 0, "d_ino");
_Static_assert(offsetof(struct dirent, d_type) == 8, "d_type");
_Static_assert(offsetof(struct dirent, d_name) == 9, "d_name");
static const int lengths[] = {1, 14, NAME_MAX, NAME_MAX + 1, 700, 5000, 2};
#else
static const int lengths[] = {1, 14, 15, 16, 200, NAME_MAX - 1, NAME_MAX};
#endif
enum { NAMES = sizeof lengths / sizeof lengths[0] };

// The first and the last letter say which name it is, so a cut one is not taken for another.
static void make_name(int index, char *name) {
  int length = lengths[index];
  memset(name, 'x', length);
  name[0] = name[length - 1] = 'a' + index;
  name[length] = '\0';
}

#ifdef FAKE_HOST
// Copies as much as there is room for, as a host does.
__wasi_errno_t __wrap___wasi_fd_readdir(__wasi_fd_t fd, uint8_t *buffer, __wasi_size_t room,
                                        __wasi_dircookie_t cookie, __wasi_size_t *used) {
  *used = 0;
  for (int i = cookie; i < NAMES && *used < room; i++) {
    static char entry[sizeof(__wasi_dirent_t) + 5001];
    __wasi_dirent_t head = {.d_next = i + 1, .d_ino = i + 1, .d_namlen = lengths[i],
                            .d_type = __WASI_FILETYPE_REGULAR_FILE};
    memcpy(entry, &head, sizeof head);
    make_name(i, entry + sizeof head);
    size_t size = sizeof head + lengths[i], left = room - *used;
    if (size > left) size = left;
    memcpy(buffer + *used, entry, size);
    *used += size;
  }
  return __WASI_ERRNO_SUCCESS;
}
#endif

static int found[NAMES], failures;

static void fail(const char *who, const char *what, const char *name) {
  printf("FAIL: %s: %s, name of %zu bytes\n", who, what, strlen(name));
  failures++;
}

static void check(const char *who, const struct dirent *entry) {
  char name[5001];
  int index = entry->d_name[0] - 'a';
  if (index < 0 || index >= NAMES) return;
  make_name(index, name);
  if (strcmp(entry->d_name, name)) return fail(who, "another name", entry->d_name);
  found[index]++;
}

static void check_copy(const char *who, const struct dirent *entry) {
  check(who, entry);
#ifdef __wasi__
  if (malloc_usable_size((void *)entry) < sizeof *entry) fail(who, "a short record", entry->d_name);
#endif
  struct dirent copy = *entry;
  if (strlen(entry->d_name) <= NAME_MAX && strcmp(copy.d_name, entry->d_name)) {
    fail(who, "a copy without its name", entry->d_name);
  }
}

static void report(const char *who) {
  for (int i = 0; i < NAMES; i++) {
    printf("%s: %d times a name of %d bytes\n", who, found[i], lengths[i]);
    found[i] = 0;
  }
}

static int only_names(const struct dirent *entry) { return entry->d_name[0] != '.'; }

int main(void) {
#ifndef FAKE_HOST
  char name[NAME_MAX + 2];
  for (int i = 0; i < NAMES; i++) {
    make_name(i, name);
    int fd = open(name, O_CREAT | O_WRONLY, 0644);
    if (fd < 0 || close(fd)) return perror("create"), 1;
  }
  memset(name, 'y', NAME_MAX + 1);
  name[NAME_MAX + 1] = '\0';
  int longer = open(name, O_CREAT | O_WRONLY, 0644);
  int is_refused = longer < 0 && errno == ENAMETOOLONG;
  printf("one byte more: %s\n", is_refused ? "ENAMETOOLONG" : "something else");
#endif
  DIR *dir = opendir(".");
  if (!dir) return perror("opendir"), 1;
  const struct dirent *entry;
  while ((entry = readdir(dir))) check_copy("readdir", entry);
  report("readdir");
  rewinddir(dir);
  while ((entry = readdir(dir))) check_copy("readdir after rewinddir", entry);
  report("readdir after rewinddir");
  closedir(dir);

  struct dirent **entries;
  int count = scandir(".", &entries, only_names, alphasort);
  printf("scandir: %d\n", count);
  for (int i = 0; i < count; i++) {
    check("scandir", entries[i]);
    free(entries[i]);
  }
  if (count >= 0) free(entries);
  report("scandir");
  return failures != 0;
}
