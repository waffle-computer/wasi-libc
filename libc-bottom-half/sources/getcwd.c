#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wasi/api.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/preopen_path.h>
#include <wasi/report-error.h>
#ifdef __wasip1__
#include <wasi/waffle_posix.h>
#endif

#if defined(__wasip2__) || defined(__wasip3__)
#include <stddefer.h>
#endif

#include "lock.h"

#ifndef __webp2__
char *__wasilibc_cwd = "/";
// Whether `__wasilibc_cwd` was malloc'd, and so must be freed when `chdir`
// replaces it.
int __wasilibc_cwd_mallocd = 0;
DECLARE_WEAK_LOCK(__wasilibc_cwd_lock);
#endif

#if defined(__wasip2__) || defined(__wasip3__)
static _Atomic _Bool cwd_initialized = false;

// Starts the cwd at `wasi:cli/environment.initial-cwd` the first time the cwd
// is needed. Returns 0 on success, or -1 with `errno` set to `ENOMEM`, in which
// case a later call tries again. The caller must not hold
// `__wasilibc_cwd_lock`.
//
// The host's path is used as-is, except that a `/` is prepended if it doesn't
// start with one, since `getcwd` must return an absolute path. Components like
// `.` and `..` are left alone, as they are everywhere else in wasi-libc's path
// handling, and it's up to the host to resolve them. An empty path leaves the
// cwd at `/`. The host's path is used even if no preopen covers it, in which
// case relative paths fail with `ENOENT` instead of silently resolving against
// `/`.
static int ensure_cwd(void) {
  if (cwd_initialized)
    return 0;

#ifdef __wasip2__
  wasip2_string_t initial;
  bool is_some = environment_initial_cwd(&initial);
#else
  wasip3_string_t initial;
  bool is_some = environment_get_initial_cwd(&initial);
#endif
  char *cwd = NULL;
  if (is_some) {
#ifdef __wasip2__
    defer wasip2_string_free(&initial);
#else
    defer wasip3_string_free(&initial);
#endif
    const char *path = (const char *)initial.ptr;
    size_t len = initial.len;
    if (len > 0) {
      size_t slash = path[0] == '/' ? 0 : 1;
      cwd = malloc(slash + len + 1);
      if (cwd == NULL) {
        errno = ENOMEM;
        return -1;
      }
      cwd[0] = '/';
      memcpy(cwd + slash, path, len);
      cwd[slash + len] = 0;
    }
  }

  WEAK_LOCK(__wasilibc_cwd_lock);
  defer WEAK_UNLOCK(__wasilibc_cwd_lock);
  if (cwd_initialized) {
    // Another thread got here first.
    free(cwd);
    return 0;
  }
  if (cwd != NULL) {
    __wasilibc_cwd = cwd;
    __wasilibc_cwd_mallocd = 1;
  }
  cwd_initialized = true;
  return 0;
}
#endif

#ifdef __wasip1__
static __wasi_errno_t waffle_getcwd_into(char *buf, size_t size) {
  if (size == 0)
    return __WASI_ERRNO_INVAL;
  uint32_t cap = (size - 1 > UINT32_MAX) ? UINT32_MAX : (uint32_t)(size - 1);
  uint32_t used = 0;
  __wasi_errno_t err = __waffle_getcwd_hook(buf, cap, &used);
  if (err != 0)
    return err;
  buf[used] = '\0';
  return 0;
}

static __wasi_errno_t waffle_getcwd_alloc(size_t size, char **out_buf) {
  if (size > 0) {
    char *alloc = malloc(size);
    if (!alloc)
      return __WASI_ERRNO_NOMEM;
    __wasi_errno_t err = waffle_getcwd_into(alloc, size);
    if (err != 0) {
      free(alloc);
      return err;
    }
    *out_buf = alloc;
    return 0;
  }
  uint32_t needed = 0;
  __wasi_errno_t err = __waffle_getcwd_hook(NULL, 0, &needed);
  if (err != __WASI_ERRNO_RANGE && err != 0)
    return err;
  for (;;) {
    if (needed == UINT32_MAX)
      return __WASI_ERRNO_NOMEM;
    char *alloc = malloc((size_t)needed + 1);
    if (!alloc)
      return __WASI_ERRNO_NOMEM;
    uint32_t used = 0;
    err = __waffle_getcwd_hook(alloc, needed, &used);
    if (err == 0) {
      alloc[used] = '\0';
      *out_buf = alloc;
      return 0;
    }
    free(alloc);
    if (err != __WASI_ERRNO_RANGE)
      return err;
    needed = used;
  }
}

#endif

#ifndef __webp2__
// Called with the cwd lock held. Never lend a reference to the global name.
static char *local_getcwd(char *buf, size_t size) {
  size_t len = strlen(__wasilibc_cwd) + 1;
  if (buf && size < len) {
    errno = ERANGE;
    return NULL;
  }
  if (buf)
    return memcpy(buf, __wasilibc_cwd, len);
  char *copy = strdup(__wasilibc_cwd);
  if (!copy)
    errno = ENOMEM;
  return copy;
}
#endif

char *getcwd(char *buf, size_t size) {
#if defined(__wasip1__) || defined(__wasip2__) || defined(__wasip3__)
#ifdef __wasip1__
  int kernel = __waffle_cwd_route() == __WAFFLE_CWD_KERNEL;
  if (!kernel) {
    WEAK_LOCK(__wasilibc_cwd_lock);
    if (!__waffle_cwd_route_hook || __wasilibc_cwd_mallocd)
      goto local;
    WEAK_UNLOCK(__wasilibc_cwd_lock);
  }

  // A first local chdir may publish while the host is reading the name.
  // Recheck before accepting either its answer or its error.
  char *result = buf;
  int error =
      buf ? waffle_getcwd_into(buf, size) : waffle_getcwd_alloc(size, &result);
  if (!kernel) {
    WEAK_LOCK(__wasilibc_cwd_lock);
    if (__wasilibc_cwd_mallocd) {
      if (!buf)
        free(result);
      goto local;
    }
    WEAK_UNLOCK(__wasilibc_cwd_lock);
  }
  if (error)
    errno = error;
  return error ? NULL : result;

local:
#else
  if (ensure_cwd() < 0)
    return NULL;
  WEAK_LOCK(__wasilibc_cwd_lock);
#endif
  buf = local_getcwd(buf, size);
  WEAK_UNLOCK(__wasilibc_cwd_lock);
  return buf;
#elif defined(__webp2__)
  (void)buf;
  (void)size;
  WASILIBC_LOG_UNSUPPORTED("getcwd");
  errno = ENOENT;
  return NULL;
#else
#error "Unknown WASI version"
#endif
}

#ifndef __webp2__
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
int __wasilibc_find_preopen(const char *path, const char **borrowed,
                            char **owned, char **relative, size_t *capacity,
                            int can_realloc) {
  if (!*path) {
    errno = ENOENT;
    return -1;
  }
#if defined(__wasip2__) || defined(__wasip3__)
  // An absolute first chdir must initialize the host cwd before replacing it.
  if (ensure_cwd() < 0)
    return -1;
#endif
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
  return __wasilibc_find_preopen(path, abs_prefix, NULL, relative_buf,
                                  relative_buf_len, can_realloc);
}

// See the documentation in libc-find-relpath.h.
int __wasilibc_find_relpath(const char *path, const char **abs_prefix,
                            char **relative_path, size_t relative_path_len) {
  return __wasilibc_find_relpath_alloc(path, abs_prefix, relative_path,
                                       &relative_path_len, 0);
}
#endif
