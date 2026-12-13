// Drive the actual profile over wrapped imports. Each invocation represents
// one command image with one route, independent of the registered prefixes.
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/libc.h>
#include <wasi/waffle_posix.h>

enum { ROOT = 10, MOUNT, NEWEST, EXPLICIT, NEXT };
enum { INVALID_ROUTE = 2 };
static int route = __WAFFLE_CWD_PREOPENS;
static int host_error, host_reads, publish, changes, fd_changes;
static const char *host_name = "/mount/old";

int32_t __wrap___waffle_runtime_fs_cwd_route(void) { return route; }

uint32_t __wrap___waffle_runtime_fs_getcwd(char *buf, uint32_t cap,
                                           uint32_t *used) {
  host_reads++;
  if (publish && cap) {
    publish = 0;
    assert(chdir("/mount/new") == 0);
  }
  if (!publish && host_error)
    return host_error;
  *used = strlen(host_name);
  if (*used > cap)
    return ERANGE;
  memcpy(buf, host_name, *used);
  return 0;
}

uint32_t __wrap___waffle_runtime_fs_chdir(const char *name, uint32_t len) {
  assert(route == __WAFFLE_CWD_KERNEL && len == strlen(name));
  changes++;
  return host_error;
}

uint32_t __wrap___waffle_runtime_fs_fchdir(uint32_t fd) {
  assert(fd == MOUNT);
  fd_changes++;
  return host_error;
}

int __wrap_fstatat(int fd, const char *name, struct stat *st, int flags) {
  assert(route == __WAFFLE_CWD_PREOPENS && fd == NEWEST && !flags);
  if (strcmp(name, "new") && strcmp(name, "old")) {
    errno = EACCES;
    return -1;
  }
  st->st_mode = S_IFDIR;
  return 0;
}

static int calls, oldfd, newfd, follow, denial;
static const char *oldname, *newname;

static void expect(int from, const char *old, int to, const char *new) {
  oldfd = from;
  oldname = old;
  newfd = to;
  newname = new;
  calls = follow = denial = 0;
}

static void record(int from, const char *old, int to, const char *new) {
  assert(++calls == 1);
  assert(from == oldfd && !strcmp(old, oldname));
  assert(to == newfd && !strcmp(new, newname));
}

__wasi_errno_t __wrap___wasi_path_rename(__wasi_fd_t from, const char *old,
                                         __wasi_fd_t to, const char *new) {
  record(from, old, to, new);
  return denial;
}

__wasi_errno_t __wrap___wasi_path_link(__wasi_fd_t from,
                                       __wasi_lookupflags_t flags,
                                       const char *old, __wasi_fd_t to,
                                       const char *new) {
  assert(flags == follow);
  record(from, old, to, new);
  return denial;
}

uint32_t __wrap___waffle_runtime_fs_path_mkfifo(uint32_t fd, const char *path,
                                                uint32_t len, uint32_t mode) {
  assert(len == strlen(path) && mode == 0600);
  assert(++calls == 1 && fd == (uint32_t)oldfd && !strcmp(path, oldname));
  return denial;
}

static void mount(int fd, const char *prefix) {
  assert(__wasilibc_register_preopened_fd(fd, prefix) == 0);
}

static void expect_name(const char *name) {
  char buf[64];
  assert(getcwd(buf, sizeof buf) == buf && !strcmp(buf, name));
}

static void public_fd(void) {
  char buf[64], *rel = buf;
  const char *prefix;
  assert(__wasilibc_find_relpath("a", &prefix, &rel, sizeof buf) == NEWEST);
  assert(!strcmp(prefix, "mount") && !strcmp(rel, "old/a"));
  assert(__wasilibc_find_relpath("", &prefix, &rel, sizeof buf) == -1 &&
         errno == ENOENT);
}

static void kernel(void) {
  route = __WAFFLE_CWD_KERNEL;
  // There is no root. An error cannot cause a retry against the scoped fd.
  expect(AT_FDCWD, "./a", AT_FDCWD, "../b");
  denial = EBADF;
  assert(rename("./a", "../b") == -1 && errno == EBADF && calls == 1);
  expect(AT_FDCWD, "./a", NEWEST, "b");
  assert(link("./a", "/mount/b") == 0 && calls == 1);
  assert(!host_reads);
  public_fd();
  mount(ROOT, "/");
  assert(chdir("new") == 0 && changes == 1);
  assert(fchdir(MOUNT) == 0 && fd_changes == 1);
  host_name = "/renamed";
  expect_name(host_name);
  host_error = ENOSYS;
  char buf[64];
  assert(!getcwd(buf, sizeof buf) && errno == ENOSYS);
  assert(chdir("/mount/new") == -1 && errno == ENOSYS && changes == 2);
  assert(fchdir(MOUNT) == -1 && errno == ENOSYS && fd_changes == 2);
  __wasilibc_reset_preopens();
  expect(AT_FDCWD, "x/../a", 0, NULL);
  assert(mkfifo("x/../a", 0600) == 0 && calls == 1);
}

static void mixed(void) {
  expect(EXPLICIT, "./a", NEWEST, "old/b");
  assert(renameat(EXPLICIT, "./a", AT_FDCWD, "b") == 0 && calls == 1);
  calls = 0;
  assert(__wasilibc_rename_oldat(EXPLICIT, "./a", "b") == 0 && calls == 1);
  calls = 0;
  assert(__wasilibc_link_oldat(EXPLICIT, "./a", "b", 0) == 0 && calls == 1);
  expect(NEWEST, "old/a", EXPLICIT, "./b");
  follow = __WASI_LOOKUPFLAGS_SYMLINK_FOLLOW;
  assert(linkat(AT_FDCWD, "a", EXPLICIT, "./b", AT_SYMLINK_FOLLOW) == 0 &&
         calls == 1);
  calls = 0;
  assert(__wasilibc_link_newat("a", EXPLICIT, "./b", AT_SYMLINK_FOLLOW) == 0 &&
         calls == 1);
  calls = 0;
  assert(__wasilibc_rename_newat("a", EXPLICIT, "./b") == 0 && calls == 1);
  expect(NEWEST, "old/a", NEWEST, "old/b");
  assert(__wasilibc_link("a", "b", 0) == 0 && calls == 1);
}

// Fail the final composition after the first operand and cwd are allocated.
static int fail_resize;
void *__real_realloc(void *, size_t);
void *__wrap_realloc(void *ptr, size_t len) {
  if (ptr && fail_resize) {
    fail_resize = 0;
    errno = ENOMEM;
    return NULL;
  }
  return __real_realloc(ptr, len);
}

static void errors(void) {
  calls = 0;
  assert(rename("a", "") == -1 && errno == ENOENT);
  assert(linkat(EXPLICIT, "", EXPLICIT, "b", 0) == -1 && errno == ENOENT);
  assert(link("/mountable/a", "b") == -1 && errno == ENOENT);
  assert(rename("/mount/a", "/outside") == -1 && errno == ENOENT);
  assert(chdir("missing") == -1 && errno == EACCES);
  expect_name(host_name);
  fail_resize = 1;
  assert(rename("a", "b") == -1 && errno == ENOMEM && !fail_resize);
  fail_resize = 1;
  assert(mkfifo("a", 0600) == -1 && errno == ENOMEM && !fail_resize);
  host_error = ENOSYS;
  assert(fchdir(-1) == -1 && errno == EBADF && !fd_changes);
  assert(fchdir(MOUNT) == -1 && errno == ENOSYS && fd_changes == 1);
  assert(open("a", O_RDONLY) == -1 && errno == ENOSYS);
  host_error = ENOMEM;
  assert(rename("a", "b") == -1 && errno == ENOMEM);
  assert(mkfifo("a", 0600) == -1 && errno == ENOMEM);
  host_error = EIO;
  assert(linkat(EXPLICIT, "a", AT_FDCWD, "b", 0) == -1 && errno == EIO);
  assert(!calls);
  mount(ROOT, "/");
  expect(NEWEST, "a", ROOT, "mountable/b");
  denial = EACCES;
  assert(renameat(EXPLICIT, "/mount/a", EXPLICIT, "/mountable/b") == -1 &&
         errno == EACCES && calls == 1);
  host_error = 0;
}

#ifdef WITH_BARRIERS
// Interleave immediately after the first table unlock. With two independent
// lookups, the second operand would now see a different registration.
enum mutation { NONE, REGISTER, RESET, SWITCH };
static enum mutation pending;
extern volatile int __wasilibc_cwd_lock;
void __real___unlock(volatile int *);
void __wrap___unlock(volatile int *lock) {
  __real___unlock(lock);
  if (!pending || (pending == SWITCH) != (lock == &__wasilibc_cwd_lock))
    return;
  enum mutation action = pending;
  pending = NONE;
  if (action == SWITCH) {
    assert(chdir("/mount/new") == 0);
    return;
  }
  if (action == RESET)
    __wasilibc_reset_preopens();
  mount(NEXT, "/mount");
}

static void interleave(void) {
  assert(chdir("/mount/old") == 0);
  expect(NEWEST, "old/a", NEWEST, "old/b");
  pending = SWITCH;
  assert(rename("a", "b") == 0 && calls == 1 && !pending);
  expect_name("/mount/new");
  expect(NEWEST, "a", NEWEST, "b");
  pending = REGISTER;
  assert(link("/mount/a", "/mount/b") == 0 && calls == 1 && !pending);
  mount(NEWEST, "/mount");
  calls = 0;
  pending = RESET;
  assert(renameat(EXPLICIT, "/mount/a", EXPLICIT, "/mount/b") == 0 &&
         calls == 1 && !pending);
  expect(NEXT, "a", NEXT, "b");
  assert(linkat(EXPLICIT, "/mount/a", EXPLICIT, "/mount/b", 0) == 0 &&
         calls == 1);
}
#endif

static void publication(const char *operation, int error) {
  publish = 1;
  host_error = error;
  expect(NEWEST, "new/a", NEWEST, "new/b");
  if (!strcmp(operation, "name"))
    expect_name("/mount/new");
  else if (!strcmp(operation, "single"))
    assert(mkfifo("a", 0600) == 0 && calls == 1);
  else if (!strcmp(operation, "pair"))
    assert(link("a", "b") == 0 && calls == 1);
  else
    abort();
  assert(!publish && !changes);
  int before = host_reads;
  expect_name("/mount/new");
  assert(host_reads == before);
}

int main(int argc, char **argv) {
  assert(argc >= 2);
  mount(MOUNT, "/mount");
  mount(NEWEST, "/mount");
  if (!strcmp(argv[1], "invalid")) {
    route = INVALID_ROUTE;
    return chdir("/mount/new");
  }
  if (!strcmp(argv[1], "kernel")) {
    kernel();
    return 0;
  }
  if (!strcmp(argv[1], "preopens")) {
    public_fd();
    mixed();
    errors();
    assert(!changes);
    return 0;
  }
#ifdef WITH_BARRIERS
  if (!strcmp(argv[1], "barriers")) {
    interleave();
    return 0;
  }
#endif
  publication(argv[1], argc == 3 ? EIO : 0);
  return 0;
}
