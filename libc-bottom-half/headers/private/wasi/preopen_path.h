#ifndef __wasi_preopen_path_h
#define __wasi_preopen_path_h

#include <stdlib.h>

// The resolved name borrows either the input or this operand's allocation.
// Keep that allocation until the syscall returns, including across re-entry.
struct __wasilibc_path {
  int fd;
  const char *name;
  char *storage;
};

static inline void __wasilibc_path_release(struct __wasilibc_path *path) {
  if (path->storage)
    free(path->storage);
}

#define __WASILIBC_PATH(var, dirfd, path)                                      \
  struct __wasilibc_path var                                                   \
      __attribute__((cleanup(__wasilibc_path_release))) = {.fd = (dirfd),      \
                                                           .name = (path)}

// A plain link without chdir treats relative names as rooted at "/".
__attribute__((__weak__)) int
__wasilibc_absolutize(struct __wasilibc_path *first,
                      struct __wasilibc_path *second);

int __wasilibc_resolve_paths(struct __wasilibc_path *first,
                             struct __wasilibc_path *second);
int __wasilibc_find_abspath_owned(const char *path, char **prefix,
                                  const char **relative);

extern int __wasilibc_cwd_mallocd;
#endif
