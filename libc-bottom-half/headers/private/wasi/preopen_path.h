#ifndef __wasi_preopen_path_h
#define __wasi_preopen_path_h

#include <stdlib.h>

#ifdef __wasip1__
#include <wasi/api.h>

// Path-free links use weak passthroughs. The process profile supplies the
// duplication import so ordinary path users never acquire that dependency.
typedef int32_t (*__wasilibc_dup_fn)(uint32_t, uint32_t, uint32_t);
__wasi_errno_t __wasilibc_close_preopen_fd(int fd);
__wasi_errno_t __wasilibc_renumber_preopen_fd(int fd, int newfd);
int32_t __wasilibc_dup_exact_preopen_fd(int fd, int newfd, uint32_t mode,
                                        __wasilibc_dup_fn dup_fn);
#endif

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

#if defined(__wasip2__) || defined(__wasip3__)
int __wasilibc_ensure_cwd(void);
#endif

int __wasilibc_absolutize(struct __wasilibc_path *first,
                          struct __wasilibc_path *second);

int __wasilibc_find_preopen(const char *path, const char **borrowed,
                            char **owned, char **relative, size_t *capacity,
                            int can_realloc);

int __wasilibc_resolve_paths(struct __wasilibc_path *first,
                             struct __wasilibc_path *second);
int __wasilibc_find_abspath_owned(const char *path, char **prefix,
                                  const char **relative);

extern int __wasilibc_cwd_mallocd;
#endif
