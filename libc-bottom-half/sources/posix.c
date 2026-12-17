//! POSIX-like functions supporting absolute path arguments, implemented in
//! terms of `__wasilibc_resolve_paths` and `*at`-style functions.

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <utime.h>
#include <wasi/libc-nocwd.h>
#include <wasi/libc.h>
#include <wasi/preopen_path.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_posix.h>

static int open_mode(const char *path, int oflag, mode_t mode) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __waffle_nocwd_openat_mode(resolved.fd, resolved.name, oflag, mode);
}

int open(const char *path, int oflag, ...) {
  mode_t mode = 0;
  if ((oflag & O_CREAT) != 0) {
    va_list ap;
    va_start(ap, oflag);
    mode = va_arg(ap, mode_t);
    va_end(ap);
  }
  // A FIFO open blocks. The point acts after open_mode freed the path.
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer, open_mode(path, oflag, mode));
}

// open without its cancellation point, for libc's own opens.
int __open_nocancel(const char *path, int oflag, mode_t mode) {
  return open_mode(path, oflag, mode);
}

// See the documentation in libc.h. Creation uses fopen's mode, 0666. fopen's
// open is not a cancellation point, as musl's is not.
int __wasilibc_open_nomode(const char *path, int oflag) {
  return open_mode(path, oflag, 0666);
}

int access(const char *path, int amode) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_faccessat(resolved.fd, resolved.name, amode, 0);
}

ssize_t readlink(const char *restrict path, char *restrict buf,
                 size_t bufsize) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_readlinkat(resolved.fd, resolved.name, buf, bufsize);
}

int stat(const char *restrict path, struct stat *restrict buf) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_fstatat(resolved.fd, resolved.name, buf, 0);
}

int lstat(const char *restrict path, struct stat *restrict buf) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_fstatat(resolved.fd, resolved.name, buf,
                                  AT_SYMLINK_NOFOLLOW);
}

int utime(const char *path, const struct utimbuf *times) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_utimensat(
      resolved.fd, resolved.name,
      times ? ((struct timespec[2]){{.tv_sec = times->actime},
                                    {.tv_sec = times->modtime}})
            : NULL,
      0);
}

int utimes(const char *path, const struct timeval times[2]) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_utimensat(
      resolved.fd, resolved.name,
      times
          ? ((struct timespec[2]){
                {.tv_sec = times[0].tv_sec, .tv_nsec = times[0].tv_usec * 1000},
                {.tv_sec = times[1].tv_sec, .tv_nsec = times[1].tv_usec * 1000},
            })
          : NULL,
      0);
}

int unlink(const char *path) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  // `unlinkat` imports `__wasi_path_remove_directory` even when
  // `AT_REMOVEDIR` isn't passed. Instead, use a specialized function which
  // just imports `__wasi_path_unlink_file`.
  return __wasilibc_nocwd___wasilibc_unlinkat(resolved.fd, resolved.name);
}

int rmdir(const char *path) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd___wasilibc_rmdirat(resolved.fd, resolved.name);
}

int remove(const char *path) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  // First try to remove it as a file.
  int r = __wasilibc_nocwd___wasilibc_unlinkat(resolved.fd, resolved.name);
  if (r != 0 && (errno == EISDIR || errno == ENOENT || errno == EACCES ||
                 errno == EPERM)) {
    // That failed, but it might be a directory.
    r = __wasilibc_nocwd___wasilibc_rmdirat(resolved.fd, resolved.name);

    // If it isn't a directory, we lack capabilities to remove it as a file.
    if (errno == ENOTDIR)
      errno = ENOENT;
  }
  return r;
}

int mkdir(const char *path, mode_t mode) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __waffle_nocwd_mkdirat_mode(resolved.fd, resolved.name, mode);
}

int mkfifo(const char *path, mode_t mode) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __waffle_nocwd_mkfifoat(resolved.fd, resolved.name, mode);
}

int __waffle_truncate(const char *path, off_t length) {
  if (!__waffle_path_truncate_hook)
    return 1;
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  __wasi_errno_t error = __waffle_path_truncate_hook(resolved.fd, resolved.name,
                                                     (__wasi_filesize_t)length);
  if (error == 0)
    return 0;
  errno = error;
  return -1;
}

DIR *opendir(const char *dirname) {
  __WASILIBC_PATH(resolved, AT_FDCWD, dirname);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return NULL;

  return __wasilibc_nocwd_opendirat(resolved.fd, resolved.name);
}

int scandir(const char *restrict dir, struct dirent ***restrict namelist,
            int (*filter)(const struct dirent *),
            int (*compar)(const struct dirent **, const struct dirent **)) {
  __WASILIBC_PATH(resolved, AT_FDCWD, dir);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_scandirat(resolved.fd, resolved.name, namelist,
                                    filter, compar);
}

int symlink(const char *target, const char *linkpath) {
  __WASILIBC_PATH(resolved, AT_FDCWD, linkpath);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_symlinkat(target, resolved.fd, resolved.name);
}

int link(const char *old, const char *new) {
  return linkat(AT_FDCWD, old, AT_FDCWD, new, 0);
}

int rename(const char *old, const char *new) {
  return renameat(AT_FDCWD, old, AT_FDCWD, new);
}

int chmod(const char *path, mode_t mode) {
  return __waffle_chmod(path, mode, 0);
}

// Like `fchmodat`, but without the `at` part.
int __waffle_chmod(const char *path, mode_t mode, int flag) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __waffle_nocwd_fchmodat(resolved.fd, resolved.name, mode, flag);
}

// Waffle: Preview 1 derives these from statfs (waffle_statfs.c).
#ifndef __wasip1__
int statvfs(const char *__restrict path, struct statvfs *__restrict buf) {
  (void)path;
  (void)buf;
  // TODO: We plan to support this eventually in WASI, but not yet.
  // Meanwhile, we provide a stub so that libc++'s `<filesystem>`
  // implementation will build unmodified.
  errno = ENOSYS;
  return -1;
}

int fstatvfs(int fd, struct statvfs *buf) {
  (void)fd;
  (void)buf;
  // TODO: We plan to support this eventually in WASI, but not yet.
  // Meanwhile, we provide a stub so that libc++'s `<filesystem>`
  // implementation will build unmodified.
  errno = ENOSYS;
  return -1;
}
#endif

// Like `access`, but with `faccessat`'s flags argument.
int __wasilibc_access(const char *path, int mode, int flags) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_faccessat(resolved.fd, resolved.name, mode, flags);
}

// Like `utimensat`, but without the `at` part.
int __wasilibc_utimens(const char *path, const struct timespec times[2],
                       int flags) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_utimensat(resolved.fd, resolved.name, times, flags);
}

// Like `stat`, but with `fstatat`'s flags argument.
int __wasilibc_stat(const char *__restrict path, struct stat *__restrict st,
                    int flags) {
  __WASILIBC_PATH(resolved, AT_FDCWD, path);
  if (__wasilibc_resolve_paths(&resolved, NULL))
    return -1;

  return __wasilibc_nocwd_fstatat(resolved.fd, resolved.name, st, flags);
}

int __wasilibc_link(const char *oldpath, const char *newpath, int flags) {
  return linkat(AT_FDCWD, oldpath, AT_FDCWD, newpath, flags);
}

int __wasilibc_link_oldat(int olddirfd, const char *oldpath,
                          const char *newpath, int flags) {
  return linkat(olddirfd, oldpath, AT_FDCWD, newpath, flags);
}

int __wasilibc_link_newat(const char *oldpath, int newdirfd,
                          const char *newpath, int flags) {
  return linkat(AT_FDCWD, oldpath, newdirfd, newpath, flags);
}

int __wasilibc_rename_oldat(int fromdirfd, const char *from, const char *to) {
  return renameat(fromdirfd, from, AT_FDCWD, to);
}

int __wasilibc_rename_newat(const char *from, int todirfd, const char *to) {
  return renameat(AT_FDCWD, from, todirfd, to);
}
