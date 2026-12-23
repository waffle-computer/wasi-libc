// Wasmtime supplies / at 3 and a separate /a at 4. Only /b/foo exists
// inside the root. A stale mapping would redirect /a/foo to that decoy.
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wasi/api.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/libc.h>

enum { ROOT = 3, MOUNT, INVALID = 999 };
static int fail_close, fail_dup, duplicate;
static const char *borrowed;
static int frees;
static void *table;
static int track_table, fail_prefix;

void *__real_calloc(size_t, size_t);
void *__wrap_calloc(size_t count, size_t size) {
  void *ptr = __real_calloc(count, size);
  if (track_table) {
    assert(ptr && !table);
    table = ptr;
  }
  return ptr;
}

char *__real_strdup(const char *);
char *__wrap_strdup(const char *str) {
  if (!fail_prefix)
    return __real_strdup(str);
  fail_prefix = 0;
  errno = ENOMEM;
  return NULL;
}

__wasi_errno_t __real___wasi_fd_close(__wasi_fd_t);
__wasi_errno_t __wrap___wasi_fd_close(__wasi_fd_t fd) {
  if (fail_close)
    return __WASI_ERRNO_IO;
  return __real___wasi_fd_close(fd);
}

// Preview 1 has no dup2. Install a second open of the same directory in
// the target slot, keeping the source live and the new slot unpreopened.
int32_t __wrap___waffle_rp_fd_dup(uint32_t fd, uint32_t target, uint32_t flags) {
  assert(fd == duplicate && target == MOUNT);
  if (fail_dup)
    return -ENOTSUP;
  int copy = openat(fd, ".", O_RDONLY | O_DIRECTORY);
  assert(copy >= 0);
  assert(__wasi_fd_renumber(copy, target) == 0);
  return target;
}

int32_t __wrap___waffle_rp_fd_cloexec(uint32_t fd, int32_t mode) {
  assert(fd == MOUNT);
  return 0;
}

void __real_free(void *);
void __wrap_free(void *ptr) {
  if (ptr && ptr == borrowed) {
    ++frees;
    memset(ptr, '!', strlen(ptr));
    return;
  }
  if (ptr && ptr == table)
    table = NULL;
  __real_free(ptr);
}

static int lookup(const char *name) {
  const char *relative;
  return __wasilibc_find_abspath(name, NULL, &relative);
}

// Open the name against the preopen that the table has for it now.
static int open_below(const char *name) {
  const char *relative;
  int fd = __wasilibc_find_abspath(name, NULL, &relative);
  if (fd < 0) {
    errno = ENOENT;
    return -1;
  }
  return openat(fd, relative, O_RDONLY);
}

static void check_aliases(int fd) {
  assert(lookup("/a/foo") == fd);
  assert(lookup("/alias/foo") == fd);
}

static void check_failures(void) {
  fail_close = fail_dup = 1;
  assert(close(MOUNT) == -1 && errno == EIO);
  assert(dup2(duplicate, MOUNT) == -1 && errno == ENOTSUP);
  assert(dup3(duplicate, MOUNT, O_CLOEXEC) == -1 && errno == ENOTSUP);
  assert(dup2(MOUNT, MOUNT) == MOUNT);
  assert(__wasilibc_fd_renumber(INVALID, MOUNT) == -1 && errno == EBADF);
  check_aliases(MOUNT);
  assert(lookup("/target") == duplicate);
  fail_close = fail_dup = 0;
}

static void check_renumber(void) {
  assert(__wasilibc_fd_renumber(MOUNT, duplicate) == 0);
  check_aliases(duplicate);
  assert(lookup("/target") == ROOT);
  int fd = open_below("/alias/foo");
  assert(fd >= 0 && close(fd) == 0);
  assert(close(duplicate) == 0);
}

static void mutate(const char *operation) {
  if (!strcmp(operation, "close")) {
    assert(close(MOUNT) == 0);
    assert(openat(ROOT, "b", O_RDONLY | O_DIRECTORY) == MOUNT);
    return;
  }
  if (!strcmp(operation, "dup2")) {
    assert(dup2(duplicate, MOUNT) == MOUNT);
    return;
  }
  if (!strcmp(operation, "dup3")) {
    assert(dup3(duplicate, MOUNT, O_CLOEXEC) == MOUNT);
    return;
  }
  assert(!strcmp(operation, "renumber"));
  check_renumber();
}

// With no inherited preopens a failed first strdup leaves an allocated
// table with zero entries. A successful registration can leave only a
// retired entry. Reset owns both allocations in the latter case.
static void empty_table(void) {
  track_table = fail_prefix = 1;
  assert(__wasilibc_register_preopened_fd(MOUNT, "/a") == -1);
  assert(!fail_prefix && errno == ENOMEM && table);
  __wasilibc_reset_preopens();
  assert(!table);
  assert(__wasilibc_register_preopened_fd(MOUNT, "/a") == 0);
  const char *relative;
  assert(__wasilibc_find_abspath("/a/foo", &borrowed, &relative) == MOUNT);
  assert(close(MOUNT) == -1 && errno == EBADF);
  assert(lookup("/a/foo") == -1 && errno == ENOENT);
  assert(table && !frees && !strcmp(borrowed, "a"));
  __wasilibc_reset_preopens();
  assert(!table && frees == 1);
  __real_free((void *)borrowed);
  borrowed = NULL;
  track_table = 0;
}

int main(int argc, char **argv) {
  if (argc == 1) {
    empty_table();
    return 0;
  }
  assert(argc == 2);
  const char *relative;
  assert(__wasilibc_find_abspath("/a/foo", &borrowed, &relative) == MOUNT);
  assert(!strcmp(borrowed, "a") && !strcmp(relative, "foo"));
  assert(__wasilibc_register_preopened_fd(MOUNT, "/alias") == 0);
  duplicate = openat(ROOT, "b", O_RDONLY | O_DIRECTORY);
  assert(duplicate > MOUNT);
  assert(__wasilibc_register_preopened_fd(duplicate, "/target") == 0);
  check_failures();
  mutate(argv[1]);
  check_aliases(ROOT);
  assert(open_below("/a/foo") == -1 && errno == ENOENT);
  assert(open_below("/alias/foo") == -1 && errno == ENOENT);
  assert(!frees && !strcmp(borrowed, "a"));
  assert(__wasilibc_register_preopened_fd(INVALID, "/stale") == 0);
  assert(close(INVALID) == -1 && errno == EBADF);
  assert(lookup("/stale") == ROOT);
  __wasilibc_reset_preopens();
  assert(frees == 1);
  __real_free((void *)borrowed);
  borrowed = NULL;
  return 0;
}
