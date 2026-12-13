#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __wasip1__
#include <wasi/waffle_posix.h>
#endif

#include "lock.h"

char *__wasilibc_cwd = "/";
DECLARE_WEAK_LOCK(__wasilibc_cwd_lock);

#ifdef __wasip1__
int __waffle_userspace_cwd = 0;
static int __waffle_kernel_cwd_state = 0;

int __waffle_kernel_cwd_active(void) {
  if (!__waffle_getcwd_hook)
    return 0;
  WEAK_LOCK(__wasilibc_cwd_lock);
  int cached = __waffle_userspace_cwd ? -1 : __waffle_kernel_cwd_state;
  WEAK_UNLOCK(__wasilibc_cwd_lock);
  if (cached != 0)
    return cached > 0;
  uint32_t used = 0;
  __wasi_errno_t err = __waffle_getcwd_hook(NULL, 0, &used);
  int next = (err == __WASI_ERRNO_NOSYS) ? -1 : 1;
  WEAK_LOCK(__wasilibc_cwd_lock);
  if (__waffle_kernel_cwd_state == 0)
    __waffle_kernel_cwd_state = next;
  cached = __waffle_kernel_cwd_state;
  WEAK_UNLOCK(__wasilibc_cwd_lock);
  return cached > 0;
}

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

char *__waffle_getcwd_dup(void) {
  char *allocated = NULL;
  __wasi_errno_t err = waffle_getcwd_alloc(0, &allocated);
  if (err != 0) {
    errno = err;
    return NULL;
  }
  return allocated;
}

#endif

char *getcwd(char *buf, size_t size) {
#ifdef __wasip1__
  if (__waffle_kernel_cwd_active()) {
    if (buf != NULL) {
      __wasi_errno_t err = waffle_getcwd_into(buf, size);
      if (err == 0)
        return buf;
      if (err != __WASI_ERRNO_NOSYS) {
        errno = err;
        return NULL;
      }
    } else {
      char *allocated = NULL;
      __wasi_errno_t err = waffle_getcwd_alloc(size, &allocated);
      if (err == 0)
        return allocated;
      if (err != __WASI_ERRNO_NOSYS) {
        errno = err;
        return NULL;
      }
    }
  }
#endif
  // Critical section contains no yield points, so we can use weak locks.
  WEAK_LOCK(__wasilibc_cwd_lock);
  if (!buf) {
    buf = strdup(__wasilibc_cwd);
    if (!buf) {
      errno = ENOMEM;
      WEAK_UNLOCK(__wasilibc_cwd_lock);
      return NULL;
    }
  } else {
    size_t len = strlen(__wasilibc_cwd);
    if (size < len + 1) {
      errno = ERANGE;
      WEAK_UNLOCK(__wasilibc_cwd_lock);
      return NULL;
    }
    strcpy(buf, __wasilibc_cwd);
  }
  WEAK_UNLOCK(__wasilibc_cwd_lock);
  return buf;
}
