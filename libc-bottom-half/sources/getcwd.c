#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wasi/preopen_path.h>
#ifdef __wasip1__
#include <wasi/waffle_posix.h>
#endif

#include "lock.h"

char *__wasilibc_cwd = "/";
DECLARE_WEAK_LOCK(__wasilibc_cwd_lock);

int __wasilibc_cwd_mallocd;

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

char *getcwd(char *buf, size_t size) {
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
  WEAK_LOCK(__wasilibc_cwd_lock);
#endif
  buf = local_getcwd(buf, size);
  WEAK_UNLOCK(__wasilibc_cwd_lock);
  return buf;
}
