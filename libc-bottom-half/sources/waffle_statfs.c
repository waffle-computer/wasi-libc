#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle_statfs.c is only built for WASI preview 1"
#endif
// statfs and fstatfs over the Waffle profile's runtime_fs.path_statfs and
// fd_statfs, and statvfs and fstatvfs derived from them as musl derives them
// on Linux. Without waffle-process.o every call fails with ENOSYS.
#include <errno.h>
#include <fcntl.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <wasi/preopen_path.h>
#include <wasi/waffle_posix.h>

static int statfs_result(__wasi_errno_t error) {
  if (error == 0)
    return 0;
  errno = error;
  return -1;
}

int statfs(const char *path, struct statfs *buf) {
  if (!__waffle_path_statfs_hook)
    return statfs_result(__WASI_ERRNO_NOSYS);
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;
  return statfs_result(__waffle_path_statfs_hook(
      resolved.fd, __WASI_LOOKUPFLAGS_SYMLINK_FOLLOW, resolved.name, buf));
}

int fstatfs(int fd, struct statfs *buf) {
  if (!__waffle_fd_statfs_hook)
    return statfs_result(__WASI_ERRNO_NOSYS);
  return statfs_result(__waffle_fd_statfs_hook(fd, buf));
}

// musl's src/stat/statvfs.c fixup.
static void statvfs_from_statfs(struct statvfs *out, const struct statfs *in) {
  *out = (struct statvfs){0};
  out->f_bsize = in->f_bsize;
  out->f_frsize = in->f_frsize ? in->f_frsize : in->f_bsize;
  out->f_blocks = in->f_blocks;
  out->f_bfree = in->f_bfree;
  out->f_bavail = in->f_bavail;
  out->f_files = in->f_files;
  out->f_ffree = in->f_ffree;
  out->f_favail = in->f_ffree;
  out->f_fsid = in->f_fsid.__val[0];
  out->f_flag = in->f_flags;
  out->f_namemax = in->f_namelen;
  out->f_type = in->f_type;
}

int statvfs(const char *restrict path, struct statvfs *restrict buf) {
  struct statfs fs;
  if (statfs(path, &fs) < 0)
    return -1;
  statvfs_from_statfs(buf, &fs);
  return 0;
}

int fstatvfs(int fd, struct statvfs *buf) {
  struct statfs fs;
  if (fstatfs(fd, &fs) < 0)
    return -1;
  statvfs_from_statfs(buf, &fs);
  return 0;
}
