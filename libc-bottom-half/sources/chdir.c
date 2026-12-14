#include <errno.h>
#include <fcntl.h>
#include <lock.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/preopen_path.h>
#ifdef __wasip1__
#include <wasi/waffle_posix.h>
#endif

DECLARE_WEAK_LOCK(__wasilibc_cwd_lock, extern);
extern char *__wasilibc_cwd;

// Preserve interior components (including "..") for the filesystem to walk.
static int compose(struct __wasilibc_path *operand, const char *cwd) {
  const char *path = operand->name;
  if (path[0] == '.' && path[1] == '/')
    path += 2;
  if (!strcmp(path, ".") || !strcmp(path, "./"))
    path = "";

  size_t base = strlen(cwd);
  size_t len = strlen(path);
  int slash = len && base && cwd[base - 1] != '/';
  if (len > SIZE_MAX - base - slash - 1) {
    errno = ENOMEM;
    return -1;
  }
  int copy_base = operand->storage == NULL;
  char *name = realloc(operand->storage, base + slash + len + 1);
  if (!name) {
    errno = ENOMEM;
    return -1;
  }
  if (copy_base)
    memcpy(name, cwd, base);
  if (slash)
    name[base] = '/';
  memcpy(name + base + slash, path, len + 1);
  operand->storage = name;
  operand->name = name;
  return 0;
}

// Both operands use the same owned base, even if another chdir publishes
// while we compose the names. Callers release each operand's storage.
int __wasilibc_absolutize(struct __wasilibc_path *first,
                          struct __wasilibc_path *second) {
  char *cwd = getcwd(NULL, 0);
  if (!cwd)
    return -1;
  // Grow the snapshot in place for the last name. If there are two,
  // compose the other one before realloc can move the snapshot.
  struct __wasilibc_path *last = second ? second : first;
  last->storage = cwd;
  if (first && second && compose(first, cwd))
    return -1;
  return compose(last, cwd);
}

// Public lookups always select a real preopen, even on the kernel route.
// Only chdir requests a prefix that must survive a preopen reset.
static int find_preopen(const char *path, const char **borrowed, char **owned,
                        char **relative, size_t *capacity, int can_realloc) {
  if (!*path) {
    errno = ENOENT;
    return -1;
  }
  __WASILIBC_PATH(operand, AT_FDCWD, path);
  if (*path != '/' && __wasilibc_absolutize(&operand, NULL))
    return -1;

  const char *rel;
  int fd = owned ? __wasilibc_find_abspath_owned(operand.name, owned, &rel)
                 : __wasilibc_find_abspath(operand.name, borrowed, &rel);
  if (fd < 0)
    return -1;
  size_t len = strlen(rel) + 1;
  if (*capacity < len) {
    if (!can_realloc) {
      errno = ERANGE;
      return -1;
    }
    char *tmp = realloc(*relative, len);
    if (!tmp) {
      errno = ENOMEM;
      return -1;
    }
    *relative = tmp;
    *capacity = len;
  }
  memcpy(*relative, rel, len);
  return fd;
}

int __wasilibc_find_relpath_alloc(const char *path, const char **abs_prefix,
                                  char **relative_buf, size_t *relative_buf_len,
                                  int can_realloc) {
  return find_preopen(path, abs_prefix, NULL, relative_buf, relative_buf_len,
                      can_realloc);
}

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
  size_t prefix_len = 1 + abs_len + (abs_len && rel_len);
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

  WEAK_LOCK(__wasilibc_cwd_lock);
  char *previous = __wasilibc_cwd_mallocd ? __wasilibc_cwd : NULL;
  __wasilibc_cwd = next;
  __wasilibc_cwd_mallocd = 1;
  WEAK_UNLOCK(__wasilibc_cwd_lock);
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
  int fd = find_preopen(path, NULL, &prefix, &relative, &capacity, 1);
  int result = fd < 0 ? -1 : publish_directory(fd, prefix, relative);
  int saved = errno;
  free(prefix);
  if (result < 0)
    free(relative);
  errno = saved;
  return result;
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
