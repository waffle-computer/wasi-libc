// Keep table lookups out of getcwd.o. The process profile uses getcwd even
// in programs that never look up a preopen.
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/preopen_path.h>

#ifndef __webp2__
// Public lookups always select a real preopen, even when the kernel
// resolves the paths of file calls.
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
  if (__wasilibc_ensure_cwd() < 0)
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
