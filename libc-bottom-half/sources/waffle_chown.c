// Waffle: ownership changes.
//
// A guest is one user without privileges, and the kernel has no call for guests
// that gives a file away. So a change succeeds only when it keeps the owner that
// stat reports, as Linux allows the owner of a file, and fails with EPERM when it
// would give the file another one. A plain link knows no owner: stat reports user
// 0 there, so only a change that names no owner succeeds.

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <sys/stat.h>
#include <unistd.h>

#define KEEP_USER ((uid_t)-1)
#define KEEP_GROUP ((gid_t)-1)

static int fail(int error) {
  errno = error;
  return -1;
}

static int change_owner(const struct stat *file, uid_t uid, gid_t gid) {
  if (uid == KEEP_USER && gid == KEEP_GROUP)
    return 0;
  int keeps_user = uid == KEEP_USER || uid == file->st_uid;
  int keeps_group = gid == KEEP_GROUP || gid == file->st_gid;
  if (file->st_uid == geteuid() && keeps_user && keeps_group)
    return 0;
  return fail(EPERM);
}

int fchownat(int dirfd, const char *path, uid_t uid, gid_t gid, int flag) {
  struct stat file;
  if ((flag & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH)) != 0)
    return fail(EINVAL);
  if (path == NULL)
    return fail(EFAULT);
  if (fstatat(dirfd, path, &file, flag) != 0)
    return -1;
  return change_owner(&file, uid, gid);
}

int chown(const char *path, uid_t uid, gid_t gid) {
  return fchownat(AT_FDCWD, path, uid, gid, 0);
}

int lchown(const char *path, uid_t uid, gid_t gid) {
  return fchownat(AT_FDCWD, path, uid, gid, AT_SYMLINK_NOFOLLOW);
}

int fchown(int fd, uid_t uid, gid_t gid) {
  struct stat file;
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0)
    return -1;
  // A path-only descriptor names a file and is not open for this, as on Linux.
  if ((flags & O_PATH) != 0)
    return fail(EBADF);
  if (fstat(fd, &file) != 0)
    return -1;
  return change_owner(&file, uid, gid);
}
