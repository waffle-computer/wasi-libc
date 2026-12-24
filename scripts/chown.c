// What the ownership calls answer. With KERNEL_OWNERS the program links
// waffle-process.o, and a stand-in for the kernel reports the owners. Without it
// stat knows none and reports user 0.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);          \
      _Exit(1);                                                                \
    }                                                                          \
  } while (0)

#define KEEP ((uid_t)-1)
#define STRANGER 1001u

static int refused(int result, int error) {
  int right = result == -1 && errno == error;
  errno = 0;
  return right;
}

#ifdef KERNEL_OWNERS
#include <wasi/waffle_posix.h>

enum { OWN_GROUP_FILE = 5, FOLLOW = 1 };
static uint32_t owner, group, asked_lookup;

static uint32_t report(__waffle_filestat_ext_t *out) {
  memset(out, 0, sizeof *out);
  out->stat.filetype = __WASI_FILETYPE_REGULAR_FILE;
  out->flags = __WAFFLE_FILESTAT_EXT_OWNER;
  out->uid = owner;
  out->gid = group;
  return 0;
}

uint32_t __wrap___waffle_runtime_fs_fd_filestat_ext(uint32_t fd, __waffle_filestat_ext_t *out,
                                                    uint32_t length) {
  CHECK(fd == STDOUT_FILENO && length == sizeof *out);
  return report(out);
}

uint32_t __wrap___waffle_runtime_fs_path_filestat_ext(uint32_t fd, uint32_t flags,
                                                      const char *path, uint32_t path_length,
                                                      __waffle_filestat_ext_t *out,
                                                      uint32_t length) {
  CHECK(length == sizeof *out);
  asked_lookup = flags;
  if (path_length == 4 && !memcmp(path, "gone", 4)) return ENOENT;
  return report(out);
}

static void check_owners(void) {
  uid_t me = getuid();
  gid_t us = getgid();
  owner = me;
  group = us;
  CHECK(chown("file", me, us) == 0 && asked_lookup == FOLLOW);
  CHECK(chown("file", me, KEEP) == 0 && chown("file", KEEP, us) == 0);
  CHECK(lchown("file", me, us) == 0 && asked_lookup == 0);
  CHECK(fchownat(AT_FDCWD, "file", me, us, 0) == 0 && asked_lookup == FOLLOW);
  CHECK(fchownat(STDOUT_FILENO, "", me, us, AT_EMPTY_PATH) == 0);
  CHECK(fchown(STDOUT_FILENO, me, us) == 0);
  CHECK(refused(chown("file", STRANGER, KEEP), EPERM));
  CHECK(refused(chown("file", KEEP, STRANGER), EPERM));
  CHECK(refused(chown("file", me, STRANGER), EPERM));
  CHECK(refused(chown("file", 0, 0), EPERM));
  CHECK(refused(fchown(STDOUT_FILENO, STRANGER, us), EPERM));
  CHECK(refused(chown("gone", me, us), ENOENT));

  // The owner may name the file's own group, though the caller is not in it.
  group = OWN_GROUP_FILE;
  CHECK(chown("file", me, OWN_GROUP_FILE) == 0);
  // This would change the group, and nothing can.
  CHECK(refused(chown("file", KEEP, us), EPERM));

  // Someone else's file: not even its present owner may be named.
  owner = STRANGER;
  CHECK(refused(chown("file", STRANGER, KEEP), EPERM));
  CHECK(refused(chown("file", KEEP, OWN_GROUP_FILE), EPERM));
  CHECK(refused(chown("file", me, us), EPERM));
  CHECK(chown("file", KEEP, KEEP) == 0 && fchown(STDOUT_FILENO, KEEP, KEEP) == 0);
}
#else
static void check_owners(void) {
  int fd = open("/file", O_CREAT | O_RDWR, 0644);
  CHECK(fd >= 0);
  CHECK(chown("/file", KEEP, KEEP) == 0 && fchown(fd, KEEP, KEEP) == 0);
  CHECK(refused(chown("/file", getuid(), getgid()), EPERM));
  CHECK(refused(chown("/gone", KEEP, KEEP), ENOENT));
}
#endif

int main(void) {
  check_owners();
  CHECK(refused(fchown(99, KEEP, KEEP), EBADF));
  CHECK(refused(chown(NULL, KEEP, KEEP), EFAULT));
  CHECK(refused(chown("", KEEP, KEEP), ENOENT));
  CHECK(refused(fchownat(AT_FDCWD, "file", KEEP, KEEP, 0x40000000), EINVAL));
  puts("chown ok");
  return 0;
}
