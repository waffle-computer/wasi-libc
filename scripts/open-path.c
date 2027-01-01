// Path-only opens, and the mode of an open that takes none. The guest links its own path_open_mode hook, which records
// what libc hands the host and refuses with EACCES, so every case reads as -1
// EACCES and shows the oflags, lookup flags, rights, fdflags and mode.
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <wasi/api.h>
#include <wasi/libc-nocwd.h>

#define PREOPEN_FD 3
#define CREATE_MODE 0644
#define DEFAULT_CREATE_MODE 0666
#define WAFFLE_OFLAGS_NOCTTY 16
#define WAFFLE_OFLAGS_WRITE 32
#define WAFFLE_OFLAGS_CLOEXEC 64
#define WAFFLE_OFLAGS_PATH 128
// Preview 1's oflags sit this far up in a libc open flag, and Waffle's private
// oflags right above them, where an undefined open flag bit would land.
#define OFLAGS_SHIFT 12
#define UNDEFINED_FDFLAG 0x20
#define DATA_RIGHTS                                                            \
  (__WASI_RIGHTS_FD_READ | __WASI_RIGHTS_FD_WRITE | __WASI_RIGHTS_FD_READDIR | \
   __WASI_RIGHTS_FD_DATASYNC | __WASI_RIGHTS_FD_ALLOCATE |                     \
   __WASI_RIGHTS_FD_FILESTAT_SET_SIZE)
// With the hook, libc does not ask what the directory passes on. It wants all
// but the last right, which only a socket can have.
#define EVERY_FILE_RIGHT (__WASI_RIGHTS_SOCK_ACCEPT - 1)

_Static_assert(O_PATH == O_SEARCH, "O_PATH takes O_SEARCH's bit");
_Static_assert(O_EXEC != O_PATH, "O_EXEC keeps its own bit");
_Static_assert((O_PATH & O_ACCMODE) == O_PATH, "F_GETFL reports O_PATH in the access mode");

struct open_call {
  int calls;
  __wasi_fd_t fd;
  __wasi_lookupflags_t lookup;
  char path[32];
  __wasi_oflags_t oflags;
  __wasi_rights_t base;
  __wasi_rights_t inheriting;
  __wasi_fdflags_t fdflags;
  uint32_t mode;
};

static struct open_call seen;
static int failures;

__wasi_errno_t __waffle_path_open_hook(__wasi_fd_t fd, __wasi_lookupflags_t dirflags,
                                       const char *path, __wasi_oflags_t oflags,
                                       __wasi_rights_t base, __wasi_rights_t inheriting,
                                       __wasi_fdflags_t fdflags, uint32_t mode,
                                       __wasi_fd_t *opened) {
  (void)opened;
  seen.calls++;
  seen.fd = fd;
  seen.lookup = dirflags;
  strncpy(seen.path, path, sizeof seen.path - 1);
  seen.oflags = oflags;
  seen.base = base;
  seen.inheriting = inheriting;
  seen.fdflags = fdflags;
  seen.mode = mode;
  return __WASI_ERRNO_ACCES;
}

static void expect_path_only(const char *what, int ret, const char *path,
                             __wasi_lookupflags_t lookup, __wasi_oflags_t oflags) {
  bool ok = ret == -1 && errno == EACCES && seen.calls == 1 && seen.fd == PREOPEN_FD &&
            strcmp(seen.path, path) == 0 && seen.lookup == lookup && seen.oflags == oflags &&
            (seen.base & DATA_RIGHTS) == 0 && seen.inheriting == EVERY_FILE_RIGHT &&
            seen.fdflags == 0 && seen.mode == 0;
  if (!ok) {
    printf("FAIL %s: ret %d errno %d calls %d fd %u path %s lookup %u oflags %#x base %#llx "
           "fdflags %#x mode %o\n",
           what, ret, errno, seen.calls, (unsigned)seen.fd, seen.path, (unsigned)seen.lookup,
           (unsigned)seen.oflags, (unsigned long long)seen.base, (unsigned)seen.fdflags,
           (unsigned)seen.mode);
    failures++;
  }
  memset(&seen, 0, sizeof seen);
  errno = 0;
}

static void expect_created(const char *what, int ret, mode_t mode) {
  bool ok = ret == -1 && errno == EACCES && seen.calls == 1 &&
            (seen.oflags & __WASI_OFLAGS_CREAT) != 0 && seen.mode == mode;
  if (!ok) {
    printf("FAIL %s: ret %d errno %d calls %d oflags %#x mode %o\n", what, ret, errno, seen.calls,
           (unsigned)seen.oflags, (unsigned)seen.mode);
    failures++;
  }
  memset(&seen, 0, sizeof seen);
  errno = 0;
}

static void expect_einval(const char *what, int ret) {
  if (ret != -1 || errno != EINVAL || seen.calls != 0) {
    printf("FAIL %s: ret %d errno %d calls %d oflags %#x\n", what, ret, errno, seen.calls,
           (unsigned)seen.oflags);
    failures++;
  }
  memset(&seen, 0, sizeof seen);
  errno = 0;
}

int main(void) {
  const __wasi_lookupflags_t follow = __WASI_LOOKUPFLAGS_SYMLINK_FOLLOW;
  const __wasi_oflags_t path_only = WAFFLE_OFLAGS_PATH;
  const __wasi_oflags_t directory = __WASI_OFLAGS_DIRECTORY;

  expect_path_only("O_PATH", open("/w/f", O_PATH), "f", follow, path_only);
  expect_path_only("O_SEARCH", open("/w/f", O_SEARCH), "f", follow, path_only);
  expect_path_only("O_EXEC", open("/w/f", O_EXEC), "f", follow, path_only);
  expect_path_only("O_PATH|O_RDONLY", open("/w/f", O_PATH | O_RDONLY), "f", follow, path_only);
  expect_path_only("O_PATH|O_NOFOLLOW", open("/w/link", O_PATH | O_NOFOLLOW), "link", 0,
                   path_only);
  expect_path_only("O_PATH|O_DIRECTORY|O_CLOEXEC",
                   open("/w/dir", O_PATH | O_DIRECTORY | O_CLOEXEC), "dir", follow,
                   path_only | directory | WAFFLE_OFLAGS_CLOEXEC);
  expect_path_only("O_EXEC|O_DIRECTORY", open("/w/dir", O_EXEC | O_DIRECTORY), "dir", follow,
                   path_only | directory);
  // Linux drops everything but O_DIRECTORY, O_NOFOLLOW and O_CLOEXEC before its
  // O_CREAT|O_DIRECTORY check. open reads the mode for O_CREAT, but a path-only
  // open passes 0 to the host.
  expect_path_only("O_PATH|O_CREAT|O_DIRECTORY",
                   open("/w/dir", O_PATH | O_CREAT | O_DIRECTORY, CREATE_MODE), "dir", follow,
                   path_only | directory);
  expect_path_only("O_PATH with every other flag",
                   open("/w/f",
                        O_PATH | O_RDWR | O_CREAT | O_EXCL | O_TRUNC | O_APPEND | O_NONBLOCK |
                            O_SYNC | O_NOCTTY,
                        CREATE_MODE),
                   "f", follow, path_only);
  expect_path_only("O_SEARCH|O_WRONLY|O_TRUNC", open("/w/f", O_SEARCH | O_WRONLY | O_TRUNC), "f",
                   follow, path_only);
  expect_path_only("openat O_PATH", openat(PREOPEN_FD, "f", O_PATH | O_NOFOLLOW), "f", 0,
                   path_only);
  expect_path_only("nocwd openat O_PATH",
                   __wasilibc_nocwd_openat_nomode(PREOPEN_FD, "dir", O_PATH | O_DIRECTORY),
                   "dir", follow, path_only | directory);

  // An open that takes no mode creates with fopen's.
  expect_created("nocwd openat O_CREAT|O_WRONLY",
                 __wasilibc_nocwd_openat_nomode(PREOPEN_FD, "new", O_CREAT | O_WRONLY),
                 DEFAULT_CREATE_MODE);
  expect_created("nocwd openat O_CREAT|O_RDONLY",
                 __wasilibc_nocwd_openat_nomode(PREOPEN_FD, "new", O_CREAT | O_RDONLY),
                 DEFAULT_CREATE_MODE);

  // An undefined flag bit must not forge a private oflag at the host.
  expect_einval("forged O_PATH oflag",
                open("/w/f", O_WRONLY | O_CREAT | (WAFFLE_OFLAGS_PATH << OFLAGS_SHIFT),
                     CREATE_MODE));
  expect_einval("forged NOCTTY oflag", open("/w/f", O_RDONLY | (WAFFLE_OFLAGS_NOCTTY << OFLAGS_SHIFT)));
  expect_einval("forged WRITE oflag", open("/w/f", O_RDONLY | (WAFFLE_OFLAGS_WRITE << OFLAGS_SHIFT)));
  expect_einval("forged CLOEXEC oflag",
                open("/w/f", O_RDONLY | (WAFFLE_OFLAGS_CLOEXEC << OFLAGS_SHIFT)));
  expect_einval("undefined fdflag", open("/w/f", O_RDONLY | UNDEFINED_FDFLAG));
  expect_einval("openat forged O_PATH oflag",
                openat(PREOPEN_FD, "f", O_RDONLY | (WAFFLE_OFLAGS_PATH << OFLAGS_SHIFT)));
  // A path-only open drops undefined bits with the rest, as Linux does.
  expect_path_only("O_PATH with an undefined bit",
                   open("/w/f", O_PATH | (WAFFLE_OFLAGS_WRITE << OFLAGS_SHIFT) | UNDEFINED_FDFLAG),
                   "f", follow, path_only);

  puts(failures ? "FAIL open path" : "open path ok");
  return failures != 0;
}
