#include "lock.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <lock.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/libc.h>
#ifdef __wasip1__
#include <wasi/waffle_posix.h>
#endif

DECLARE_WEAK_LOCK(__wasilibc_cwd_lock, extern);
extern char *__wasilibc_cwd;
static int __wasilibc_cwd_mallocd = 0;

#ifdef __wasip1__
static int has_root_preopen(void) {
  int saved = errno;
  const char *abs_prefix = NULL;
  const char *rel = NULL;
  int fd = __wasilibc_find_abspath("/", &abs_prefix, &rel);
  errno = saved;
  return fd >= 0;
}
#endif

int chdir(const char *path) {
#ifdef __wasip1__
  if (__waffle_chdir_hook && has_root_preopen()) {
    __wasi_errno_t err = __waffle_chdir_hook(path);
    if (err != __WASI_ERRNO_NOSYS) {
      if (err != 0) {
        errno = err;
        return -1;
      }
      return 0;
    }
  }
#endif
  // Lookup releases the cwd lock before fstatat. Keep the selected path
  // private until we publish it, even if another thread changes cwd meanwhile.
  char *relative_buf = NULL;
  size_t relative_buf_len = 0;

  // Find a preopen'd directory as well as a relative path we're anchored
  // from which we're changing directories to.
  const char *abs;
  int parent_fd = __wasilibc_find_relpath_alloc(path, &abs, &relative_buf,
                                                &relative_buf_len, 1);
  if (parent_fd == -1)
    return -1;

  // Make sure that this directory we're accessing is indeed a directory.
  struct stat dirinfo;
  int ret = fstatat(parent_fd, relative_buf, &dirinfo, 0);
  if (ret == -1 || !S_ISDIR(dirinfo.st_mode)) {
    int error = ret == -1 ? errno : ENOTDIR;
    free(relative_buf);
    errno = error;
    return -1;
  }

  // Turn our lookup buffer into the new cwd. A preopen root has relative
  // path ".", and the root preopen has an empty absolute prefix.
  size_t abs_len = strlen(abs);
  size_t rel_len = strcmp(relative_buf, ".") == 0 ? 0 : strlen(relative_buf);
  size_t prefix_len = 1 + abs_len + (abs_len && rel_len);
  char *new_cwd = realloc(relative_buf, prefix_len + rel_len + 1);
  if (new_cwd == NULL) {
    free(relative_buf);
    errno = ENOMEM;
    return -1;
  }
  memmove(new_cwd + prefix_len, new_cwd, rel_len);
  new_cwd[prefix_len + rel_len] = '\0';
  new_cwd[0] = '/';
  memcpy(new_cwd + 1, abs, abs_len);
  if (abs_len && rel_len)
    new_cwd[1 + abs_len] = '/';

  // And set our new malloc'd buffer into the global cwd, freeing the
  // previous one if necessary. The pointer and whether it was malloc'd change
  // together under the lock, so concurrent first calls never free the initial
  // "/" literal or leak a buffer another thread published.
  WEAK_LOCK(__wasilibc_cwd_lock);
  char *prev_cwd = __wasilibc_cwd;
  int prev_mallocd = __wasilibc_cwd_mallocd;
  __wasilibc_cwd = new_cwd;
  __wasilibc_cwd_mallocd = 1;
#ifdef __wasip1__
  __waffle_userspace_cwd = 1;
#endif
  WEAK_UNLOCK(__wasilibc_cwd_lock);
  if (prev_mallocd)
    free(prev_cwd);
  return 0;
}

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

// Computes an absolute path for `path` based on the current working directory.
//
// The caller must already hold `__wasilibc_cwd_lock`: this function reads the
// global cwd and writes the static `make_absolute_buf` (a pointer into which is
// returned), so both must stay stable until the caller is done with the result.
static const char *make_absolute_from(const char *cwd, const char *path) {
  static char *make_absolute_buf = NULL;
  static size_t make_absolute_len = 0;

  // If this path is absolute, then we return it as-is.
  if (path[0] == '/') {
    return path;
  }

#ifndef _REENTRANT
  // If the path is empty, or points to the current directory, then return
  // the current directory when it is the persistent __wasilibc_cwd buffer.
  if (cwd == __wasilibc_cwd &&
      (path[0] == 0 || !strcmp(path, ".") || !strcmp(path, "./"))) {
    return __wasilibc_cwd;
  }
#endif

  // If the path starts with `./` then we won't be appending that to the cwd.
  if (path[0] == '.' && path[1] == '/')
    path += 2;

  // Otherwise we'll take the current directory, add a `/`, and then add the
  // input `path`. Note that this doesn't do any normalization (like removing
  // `/./`).
  size_t cwd_len = strlen(cwd);
  size_t path_len = path ? strlen(path) : 0;
  int need_slash = cwd_len > 0 && cwd[cwd_len - 1] == '/' ? 0 : 1;
  size_t alloc_len = cwd_len + path_len + 1 + need_slash;
  if (alloc_len > make_absolute_len) {
    char *tmp = realloc(make_absolute_buf, alloc_len);
    if (tmp == NULL) {
      return NULL;
    }
    make_absolute_buf = tmp;
    make_absolute_len = alloc_len;
  }
  strcpy(make_absolute_buf, cwd);

  if (path[0] == 0 || !strcmp(path, ".") || !strcmp(path, "./")) {
    return make_absolute_buf;
  }

  if (need_slash)
    strcpy(make_absolute_buf + cwd_len, "/");
  strcpy(make_absolute_buf + cwd_len + need_slash, path);
  return make_absolute_buf;
}

// Helper function defined only in this object file and weakly referenced from
// `preopens.c` and `posix.c` This function isn't necessary unless `chdir` is
// pulled in because all paths are otherwise absolute or relative to the root.
int __wasilibc_find_relpath_alloc(const char *path, const char **abs_prefix,
                                  char **relative_buf, size_t *relative_buf_len,
                                  int can_realloc) {
  // An empty pathname names no file (POSIX), so it must not become the cwd.
  if (path[0] == '\0') {
    errno = ENOENT;
    return -1;
  }
  char *live_cwd = NULL;
#ifdef __wasip1__
  // Public __wasilibc_find_relpath(_alloc) always returns a real preopen fd
  // (>= 0) or -1, never AT_FDCWD. When the kernel owns cwd, query live kernel
  // cwd so callers such as coreutils follow chdir/fchdir and directory renames.
  if (path[0] != '/' && __waffle_kernel_cwd_active()) {
    live_cwd = __waffle_getcwd_dup();
    if (live_cwd == NULL)
      return -1;
  }
#endif
  WEAK_LOCK(__wasilibc_cwd_lock);

  // First, make our path absolute taking the cwd into account.
  const char *abspath =
      make_absolute_from(live_cwd != NULL ? live_cwd : __wasilibc_cwd, path);
  free(live_cwd);
  if (abspath == NULL) {
    WEAK_UNLOCK(__wasilibc_cwd_lock);
    errno = ENOMEM;
    return -1;
  }

  // Next use our absolute path and split it. Find the preopened `fd` parent
  // directory and set `abs_prefix`. Next up we'll be trying to fit `rel`
  // into `relative_buf`.
  const char *rel;
  int fd = __wasilibc_find_abspath(abspath, abs_prefix, &rel);
  if (fd == -1) {
    WEAK_UNLOCK(__wasilibc_cwd_lock);
    return -1;
  }

  size_t rel_len = strlen(rel);
  if (*relative_buf_len < rel_len + 1) {
    if (!can_realloc) {
      WEAK_UNLOCK(__wasilibc_cwd_lock);
      errno = ERANGE;
      return -1;
    }
    char *tmp = realloc(*relative_buf, rel_len + 1);
    if (tmp == NULL) {
      WEAK_UNLOCK(__wasilibc_cwd_lock);
      errno = ENOMEM;
      return -1;
    }
    *relative_buf = tmp;
    *relative_buf_len = rel_len + 1;
  }
  strcpy(*relative_buf, rel);
  WEAK_UNLOCK(__wasilibc_cwd_lock);
  return fd;
}

#ifdef __wasip1__
// Internal helper used only by libc-bottom-half/sources/posix.c. Passes
// relative paths directly to the kernel via AT_FDCWD when the host maintains an
// inode-pinned kernel working directory and the process holds a '/' preopen.
// Processes with scoped preopens (no '/') delegate to __wasilibc_find_relpath_alloc
// so relative paths resolve through their scoped preopen without widening authority.
int __waffle_find_relpath_alloc(const char *path, const char **abs_prefix,
                                char **relative_buf, size_t *relative_buf_len,
                                int can_realloc) {
  if (path[0] != '/' && __waffle_kernel_cwd_active() && has_root_preopen()) {
    if (path[0] == '\0') {
      errno = ENOENT;
      return -1;
    }
    size_t rel_len = strlen(path);
    if (*relative_buf_len < rel_len + 1) {
      if (!can_realloc) {
        errno = ERANGE;
        return -1;
      }
      char *tmp = realloc(*relative_buf, rel_len + 1);
      if (tmp == NULL) {
        errno = ENOMEM;
        return -1;
      }
      *relative_buf = tmp;
      *relative_buf_len = rel_len + 1;
    }
    memcpy(*relative_buf, path, rel_len + 1);
    if (abs_prefix != NULL)
      *abs_prefix = "";
    return AT_FDCWD;
  }
  return __wasilibc_find_relpath_alloc(path, abs_prefix, relative_buf,
                                       relative_buf_len, can_realloc);
}
#endif
