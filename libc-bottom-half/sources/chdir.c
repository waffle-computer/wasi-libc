#include <errno.h>
#include <fcntl.h>
#include <lock.h>
#include <wasi/waffle_signal_lock.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasi/report-error.h>
#include <wasi/preopen_path.h>
#ifdef __wasip1__
#include <wasi/waffle_posix.h>
#endif

#ifndef __webp2__
DECLARE_WEAK_LOCK(__wasilibc_cwd_lock, extern);
extern char *__wasilibc_cwd;

static int publish_directory(int fd, const char *prefix, char *relative) {
  struct stat st;
  if (fstatat(fd, relative, &st, 0) < 0)
    return -1;
  if (!S_ISDIR(st.st_mode)) {
    errno = ENOTDIR;
    return -1;
  }

  // A preopen root has relative name ".". The root prefix is empty.
  size_t abs_len = strlen(prefix);
  size_t rel_len = strcmp(relative, ".") == 0 ? 0 : strlen(relative);
  size_t separators = 1 + (abs_len && rel_len);
  if (abs_len >= SIZE_MAX - separators ||
      rel_len >= SIZE_MAX - separators - abs_len) {
    errno = ENOMEM;
    return -1;
  }
  size_t prefix_len = separators + abs_len;
  char *next = realloc(relative, prefix_len + rel_len + 1);
  if (!next) {
    errno = ENOMEM;
    return -1;
  }
  memmove(next + prefix_len, next, rel_len);
  next[prefix_len + rel_len] = '\0';
  next[0] = '/';
  memcpy(next + 1, prefix, abs_len);
  if (abs_len && rel_len)
    next[1 + abs_len] = '/';

  __waffle_lock_enter();
  WEAK_LOCK(__wasilibc_cwd_lock);
  char *previous = __wasilibc_cwd_mallocd ? __wasilibc_cwd : NULL;
  __wasilibc_cwd = next;
  __wasilibc_cwd_mallocd = 1;
  WEAK_UNLOCK(__wasilibc_cwd_lock);
  __waffle_lock_leave();
  free(previous);
  return 0;
}

int chdir(const char *path) {
#ifdef __wasip1__
  if (__waffle_cwd_route() == __WAFFLE_CWD_KERNEL) {
    __wasi_errno_t error = __waffle_chdir_hook(path);
    if (error)
      errno = error;
    return error ? -1 : 0;
  }
#endif
  char *prefix = NULL;
  char *relative = NULL;
  size_t capacity = 0;
  int fd = __wasilibc_find_preopen(path, NULL, &prefix, &relative, &capacity, 1);
  int result = fd < 0 ? -1 : publish_directory(fd, prefix, relative);
  int saved = errno;
  free(prefix);
  if (result < 0)
    free(relative);
  errno = saved;
  return result;
}

#else
int chdir(const char *path) {
  (void)path;
  WASILIBC_LOG_UNSUPPORTED("chdir");
  errno = ENOENT;
  return -1;
}
#endif

int fchdir(int fd) {
  if (fd < 0) {
    errno = EBADF;
    return -1;
  }
#ifdef __wasip1__
  if (__waffle_fchdir_hook) {
    __wasi_errno_t err = __waffle_fchdir_hook((__wasi_fd_t)fd);
    if (err != 0) {
      errno = err;
      return -1;
    }
    return 0;
  }
#endif
  errno = ENOSYS;
  return -1;
}
