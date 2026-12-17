// Handle AT_FDCWD and absolute paths for the *at functions.
//
// In the case of an AT_FDCWD file descriptor or an absolute path, call the
// corresponding non-`at` function. This will send it through the libpreopen
// wrappers to convert the path into a directory file descriptor and relative
// path before translating it into the corresponding `__wasilibc_nocwd_*at`
// function, which then calls the appropriate WASI function.

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <wasi/libc-nocwd.h>
#include <wasi/libc.h>
#include <wasi/preopen_path.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_posix.h>
#include <wasi/report-error.h>

// If the platform doesn't define O_TMPFILE, we don't need to worry about it.
#ifndef O_TMPFILE
#define O_TMPFILE 0
#endif

static int openat_mode(int dirfd, const char *pathname, int flags,
                       mode_t mode) {
  if (dirfd == AT_FDCWD || pathname[0] == '/')
    return __open_nocancel(pathname, flags, mode);
  return __waffle_nocwd_openat_mode(dirfd, pathname, flags, mode);
}

int openat(int dirfd, const char *pathname, int flags, ...) {
  mode_t mode = 0;
  if ((flags & O_CREAT) != 0) {
    va_list ap;
    va_start(ap, flags);
    mode = va_arg(ap, mode_t);
    va_end(ap);
  }

  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(
      outer, openat_mode(dirfd, pathname, flags, mode));
}

int symlinkat(const char *target, int dirfd, const char *linkpath) {
  if (dirfd == AT_FDCWD || linkpath[0] == '/') {
    return symlink(target, linkpath);
  }

  return __wasilibc_nocwd_symlinkat(target, dirfd, linkpath);
}

ssize_t readlinkat(int dirfd, const char *__restrict pathname,
                   char *__restrict buf, size_t bufsiz) {
  if (dirfd == AT_FDCWD || pathname[0] == '/') {
    return readlink(pathname, buf, bufsiz);
  }

  return __wasilibc_nocwd_readlinkat(dirfd, pathname, buf, bufsiz);
}

int mkdirat(int dirfd, const char *pathname, mode_t mode) {
  if (dirfd == AT_FDCWD || pathname[0] == '/') {
    return mkdir(pathname, mode);
  }

  return __waffle_nocwd_mkdirat_mode(dirfd, pathname, mode);
}

int mkfifoat(int dirfd, const char *pathname, mode_t mode) {
  if (dirfd == AT_FDCWD || pathname[0] == '/') {
    return mkfifo(pathname, mode);
  }

  return __waffle_nocwd_mkfifoat(dirfd, pathname, mode);
}

// Like Linux, type 0 or S_IFREG creates an empty regular file without opening it.
// mknod is not a cancellation point, so neither is its open or close.
static int mknod_regular(int dirfd, const char *pathname, mode_t mode) {
  int fd = openat_mode(dirfd, pathname, O_RDONLY | O_CREAT | O_EXCL,
                       mode & 07777);
  if (fd < 0)
    return -1;
  __close_nocancel(fd);
  return 0;
}

// Waffle's host creates FIFOs, and regular files come from openat. Other types
// fail as for an unprivileged POSIX caller: EPERM for a known type, EINVAL for
// bits that name none.
int mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev) {
  (void)dev;
  switch (mode & S_IFMT) {
  case S_IFIFO:
    return mkfifoat(dirfd, pathname, mode);
  case 0:
  case S_IFREG:
    return mknod_regular(dirfd, pathname, mode);
  case S_IFDIR:
  case S_IFCHR:
  case S_IFBLK:
  case S_IFSOCK:
    errno = EPERM;
    return -1;
  default:
    errno = EINVAL;
    return -1;
  }
}

int mknod(const char *pathname, mode_t mode, dev_t dev) {
  return mknodat(AT_FDCWD, pathname, mode, dev);
}

int fchmodat(int dirfd, const char *pathname, mode_t mode, int flags) {
  if (dirfd == AT_FDCWD || pathname[0] == '/') {
    return __waffle_chmod(pathname, mode, flags);
  }

  return __waffle_nocwd_fchmodat(dirfd, pathname, mode, flags);
}

int scandirat(int dirfd, const char *dirp, struct dirent ***namelist,
              int (*filter)(const struct dirent *),
              int (*compar)(const struct dirent **, const struct dirent **)) {
  if (dirfd == AT_FDCWD || dirp[0] == '/') {
    return scandir(dirp, namelist, filter, compar);
  }

  return __wasilibc_nocwd_scandirat(dirfd, dirp, namelist, filter, compar);
}

int faccessat(int dirfd, const char *pathname, int mode, int flags) {
  if (dirfd == AT_FDCWD || pathname[0] == '/') {
    return __wasilibc_access(pathname, mode, flags);
  }

  return __wasilibc_nocwd_faccessat(dirfd, pathname, mode, flags);
}

int fstatat(int dirfd, const char *__restrict pathname,
            struct stat *__restrict statbuf, int flags) {
  // With AT_EMPTY_PATH an empty path operates on dirfd itself, so it must not
  // go through __wasilibc_stat (which rejects an empty path with ENOENT). For
  // AT_FDCWD that means the current working directory.
  if (dirfd == AT_FDCWD && (flags & AT_EMPTY_PATH) && pathname[0] == '\0') {
    return __wasilibc_stat(".", statbuf, flags & ~AT_EMPTY_PATH);
  }

  if (dirfd == AT_FDCWD || pathname[0] == '/') {
    return __wasilibc_stat(pathname, statbuf, flags);
  }

  return __wasilibc_nocwd_fstatat(dirfd, pathname, statbuf, flags);
}

int utimensat(int dirfd, const char *pathname, const struct timespec times[2],
              int flags) {
  if (dirfd == AT_FDCWD || pathname[0] == '/') {
    return __wasilibc_utimens(pathname, times, flags);
  }

  return __wasilibc_nocwd_utimensat(dirfd, pathname, times, flags);
}

int linkat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
           int flags) {
  __WASILIBC_PATH(old, olddirfd, oldpath);
  __WASILIBC_PATH(new, newdirfd, newpath);
  if (__wasilibc_resolve_paths(&old, &new))
    return -1;
  return __wasilibc_nocwd_linkat(old.fd, old.name, new.fd, new.name, flags);
}

int renameat(int olddirfd, const char *oldpath, int newdirfd,
             const char *newpath) {
  __WASILIBC_PATH(old, olddirfd, oldpath);
  __WASILIBC_PATH(new, newdirfd, newpath);
  if (__wasilibc_resolve_paths(&old, &new))
    return -1;
  return __wasilibc_nocwd_renameat(old.fd, old.name, new.fd, new.name);
}

int __wasilibc_unlinkat(int dirfd, const char *path) {
  if (dirfd == AT_FDCWD || path[0] == '/') {
    return unlink(path);
  }

  return __wasilibc_nocwd___wasilibc_unlinkat(dirfd, path);
}

int __wasilibc_rmdirat(int dirfd, const char *path) {
  if (dirfd == AT_FDCWD || path[0] == '/') {
    return rmdir(path);
  }

  return __wasilibc_nocwd___wasilibc_rmdirat(dirfd, path);
}
