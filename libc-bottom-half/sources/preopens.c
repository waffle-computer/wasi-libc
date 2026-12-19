//! Support for "preopens", file descriptors passed into the program from the
//! environment, with associated path prefixes, which can be used to map
//! absolute paths to capabilities with relative paths.

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <lock.h>
#include <wasi/waffle_signal_lock.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sysexits.h>
#include <wasi/api.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/libc.h>
#include <wasi/preopen_path.h>
#ifdef __wasip1__
#include <wasi/waffle_posix.h>
// Only this caller can omit cwd handling in a stock open-only link.
#pragma weak __wasilibc_absolutize
#endif
#include <wasi/report-error.h>

#if defined(__wasip2__) || defined(__wasip3__)
#include <wasi/descriptor_table.h>
#include <wasi/file.h>
#include <wasi/file_utils.h>
#endif

#if defined(__wasip1__) || defined(__wasip2__) || defined(__wasip3__)
/// Protect the preopen table during discovery, matching, registration and reset.
#ifdef __wasm_atomics__
DECLARE_STRONG_LOCK(__waffle_preopens_lock, __attribute__((__visibility__("hidden"))));
#define lock __waffle_preopens_lock
#else
DECLARE_STRONG_LOCK(lock, static);
#endif

// Even without pthreads, a handler must not see half a scan or an old
// prefix for a descriptor that the host has already closed or replaced.
static void lock_preopens(void) {
  __waffle_lock_enter();
  STRONG_LOCK(lock);
}

static void unlock_preopens(void) {
  STRONG_UNLOCK(lock);
  __waffle_lock_leave();
}

#if defined(__wasip1__)
typedef struct {
  __wasi_fd_t fd;
} preopen_state_t;

typedef __wasi_fd_t preopen_t;

// Retire the descriptor but keep borrowed prefix strings valid until reset.
#define RETIRED_FD ((__wasi_fd_t)-1)

static void assert_preopen_valid(preopen_t fd) {
  (void)fd;
  assert(fd != AT_FDCWD);
  assert(fd != RETIRED_FD);
}

#ifndef NDEBUG
static void preopen_state_assert_open(const preopen_state_t *state) {
  assert_preopen_valid(state->fd);
}
#endif

static int preopen_state_initialize(preopen_state_t *state, preopen_t fd) {
  state->fd = fd;
  return 0;
}

static int preopen_state_get_fd(const preopen_state_t *state) {
  return state->fd;
}

static void preopen_state_close(preopen_state_t *state) { (void)state; }

#elif defined(__wasip2__) || defined(__wasip3__)

typedef struct {
  int libc_fd;
} preopen_state_t;

typedef filesystem_preopens_own_descriptor_t preopen_t;

static void assert_preopen_valid(preopen_t fd) {
  (void)fd;
  assert(fd.__handle != 0);
}

#ifndef NDEBUG
static void preopen_state_assert_open(const preopen_state_t *state) {
  assert(state->libc_fd != -1);
}
#endif

static int preopen_state_initialize(preopen_state_t *state, preopen_t fd) {
  state->libc_fd = __wasilibc_add_file(fd, O_RDWR);
  if (state->libc_fd < 0)
    return -1;
  return 0;
}

static int preopen_state_get_fd(const preopen_state_t *state) {
  return state->libc_fd;
}

static void preopen_state_close(preopen_state_t *state) {
  close(state->libc_fd);
}
#else
#error "Unknown WASI version"
#endif

/// A name and file descriptor pair.
typedef struct preopen {
  /// The path prefix associated with the file descriptor.
  char *prefix;

  preopen_state_t state;
} preopen;

static bool retired(const preopen *pre) {
#ifdef __wasip1__
  return pre->state.fd == RETIRED_FD;
#else
  return false;
#endif
}

/// A simple growable array of `preopen`.
static _Atomic _Bool preopens_populated = false;
static preopen *preopens;
static size_t num_preopens;
static size_t preopen_capacity;

#ifdef NDEBUG
#define assert_invariants() // assertions disabled
#else
static void assert_invariants(void) {
  assert(num_preopens <= preopen_capacity);
  assert(preopen_capacity == 0 || preopens != NULL);
  assert(preopen_capacity == 0 ||
         preopen_capacity * sizeof(preopen) > preopen_capacity);

  for (size_t i = 0; i < num_preopens; ++i) {
    const preopen *pre = &preopens[i];
    assert(pre->prefix != NULL);
    if (!retired(pre))
      preopen_state_assert_open(&pre->state);
#ifdef __wasm__
    assert((uintptr_t)pre->prefix <
           (__uint128_t)__builtin_wasm_memory_size(0) * PAGESIZE);
#endif
  }
}
#endif

/// Allocate space for more preopens. Returns 0 on success and -1 on failure.
static int resize(void) {
  size_t start_capacity = 4;
  size_t old_capacity = preopen_capacity;
  size_t new_capacity = old_capacity == 0 ? start_capacity : old_capacity * 2;

  preopen *old_preopens = preopens;
  preopen *new_preopens = calloc(sizeof(preopen), new_capacity);
  if (new_preopens == NULL) {
    return -1;
  }

  memcpy(new_preopens, old_preopens, num_preopens * sizeof(preopen));
  preopens = new_preopens;
  preopen_capacity = new_capacity;
  free(old_preopens);

  assert_invariants();
  return 0;
}

// Normalize an absolute path. Removes leading `/` and leading `./`, so the
// first character is the start of a directory name. Additionally translate
// `.` to the empty string.
static const char *strip_prefixes(const char *path) {
  while (1) {
    if (path[0] == '/') {
      path++;
    } else if (path[0] == '.' && path[1] == '/') {
      path += 2;
    } else if (path[0] == '.' && path[1] == 0) {
      path++;
    } else {
      break;
    }
  }

  return path;
}

/// The caller holds the table lock during discovery or registration.
static int internal_register_preopened_fd_unlocked(preopen_t fd,
                                                   const char *relprefix) {
  // Check preconditions.
  assert_invariants();
  assert_preopen_valid(fd);
  assert(relprefix != NULL);

  if (num_preopens == preopen_capacity && resize() != 0)
    goto err;

  char *prefix = strdup(strip_prefixes(relprefix));
  if (prefix == NULL)
    goto err;
  size_t len = strlen(prefix);
  while (len && prefix[len - 1] == '/')
    prefix[--len] = '\0';
  preopens[num_preopens].prefix = prefix;
  if (preopen_state_initialize(&preopens[num_preopens].state, fd) < 0)
    goto err_free_prefix;
  num_preopens++;

  assert_invariants();
  return 0;

err_free_prefix:
  free(prefix);
err:
  return -1;
}

/// Are the `prefix_len` bytes pointed to by `prefix` a prefix of `path`?
static bool prefix_matches(const char *prefix, size_t prefix_len,
                           const char *path) {
  if (!prefix_len)
    return true;
  if (strncmp(path, prefix, prefix_len))
    return false;
  return path[prefix_len] == '/' || path[prefix_len] == '\0';
}

// A reset between population and locking must not leave us with a stale
// population check. Hold the lock from the check through the last match.
static void lock_populated(void) {
  for (;;) {
    __wasilibc_populate_preopens();
    lock_preopens();
    if (preopens_populated)
      return;
    unlock_preopens();
  }
}

#ifdef __wasip1__
// Update all names registered for the descriptor while still holding the
// lock across the host operation. A reset must never rediscover a closing fd.
static void replace_locked(__wasi_fd_t fd, __wasi_fd_t replacement) {
  for (size_t i = 0; i < num_preopens; ++i) {
    if (preopens[i].state.fd == fd)
      preopens[i].state.fd = replacement;
  }
}

// A lone thread can skip the section for ordinary descriptors. Once the
// scan is complete no signal-safe call adds a new prefix. A peer, on the
// other hand, could register one between this test and the descriptor call.
static bool untracked(__wasi_fd_t fd) {
#ifdef __wasm_atomics__
  (void)fd;
  return false;
#else
  if (!preopens_populated)
    return false;
  for (size_t i = 0; i < num_preopens; ++i) {
    if (preopens[i].state.fd == fd)
      return false;
  }
  return true;
#endif
}

__wasi_errno_t __wasilibc_close_preopen_fd(int fd) {
  if (fd < 0 || untracked(fd))
    return __wasi_fd_close((__wasi_fd_t)fd);
  lock_populated();
  __wasi_errno_t err = __wasi_fd_close((__wasi_fd_t)fd);
  if (!err || err == __WASI_ERRNO_BADF)
    replace_locked(fd, RETIRED_FD);
  unlock_preopens();
  return err;
}

__wasi_errno_t __wasilibc_renumber_preopen_fd(int fd, int newfd) {
  if (fd < 0 || newfd < 0)
    return __wasi_fd_renumber((__wasi_fd_t)fd, (__wasi_fd_t)newfd);
  lock_populated();
  __wasi_errno_t err = __wasi_fd_renumber((__wasi_fd_t)fd, (__wasi_fd_t)newfd);
  if (!err && fd != newfd) {
    replace_locked(newfd, RETIRED_FD);
    replace_locked(fd, newfd);
  }
  unlock_preopens();
  return err;
}

int32_t __wasilibc_dup_exact_preopen_fd(int fd, int newfd, uint32_t mode,
                                        __wasilibc_dup_fn dup_fn) {
  if (untracked(newfd))
    return dup_fn(fd, newfd, mode);
  // Dup keeps the target occupied, so a later scan can still pass it.
  lock_preopens();
  int32_t result = dup_fn(fd, newfd, mode);
  if (result >= 0 && preopens_populated)
    replace_locked(newfd, RETIRED_FD);
  unlock_preopens();
  return result;
}

int __wasilibc_register_preopened_fd(int fd, const char *prefix) {
  if (fd < 0) {
    errno = EBADF;
    return -1;
  }
  lock_populated();
  int result = internal_register_preopened_fd_unlocked((__wasi_fd_t)fd, prefix);
  unlock_preopens();
  return result;
}
#endif

// Search newest first so equal-length matches keep the latest registration.
// The returned relative name borrows the input, never the preopen table.
static int match_locked(const char *path, const char **prefix,
                        const char **relative) {
  while (*path == '/')
    path++;
  size_t match_len = 0;
  int fd = -1;
  for (size_t i = num_preopens; i > 0; --i) {
    const preopen *pre = &preopens[i - 1];
    if (retired(pre))
      continue;
    size_t len = strlen(pre->prefix);
    if (fd >= 0 && len <= match_len)
      continue;
    if (!prefix_matches(pre->prefix, len, path))
      continue;
    fd = preopen_state_get_fd(&pre->state);
    match_len = len;
    if (prefix)
      *prefix = pre->prefix;
  }
  if (fd < 0) {
    errno = ENOENT;
    return -1;
  }
  path += match_len;
  while (*path == '/')
    path++;
  *relative = *path ? path : ".";
  return fd;
}

int __wasilibc_find_abspath(const char *path, const char **abs_prefix,
                            const char **relative_path) {
  if (!*path) {
    errno = ENOENT;
    return -1;
  }
  lock_populated();
  int fd = match_locked(path, abs_prefix, relative_path);
  unlock_preopens();
  return fd;
}

int __wasilibc_find_abspath_owned(const char *path, char **prefix,
                                  const char **relative) {
  const char *selected;
  lock_populated();
  int fd = match_locked(path, &selected, relative);
  if (fd >= 0 && !(*prefix = strdup(selected))) {
    errno = ENOMEM;
    fd = -1;
  }
  unlock_preopens();
  return fd;
}

static int uses_cwd(const struct __wasilibc_path *path) {
  return path && path->fd == AT_FDCWD && *path->name != '/';
}

static int resolve_locked(struct __wasilibc_path *path) {
  if (!path)
    return 0;
  path->fd = match_locked(path->name, NULL, &path->name);
  return path->fd < 0 ? -1 : 0;
}

int __wasilibc_resolve_paths(struct __wasilibc_path *first,
                             struct __wasilibc_path *second) {
  if (!*first->name || (second && !*second->name)) {
    errno = ENOENT;
    return -1;
  }

#ifdef __wasip1__
  // Preserve the spelling of both operands. The kernel chooses the root
  // for absolute names and the current directory for relative AT_FDCWD.
  if (__waffle_cwd_route() == __WAFFLE_CWD_KERNEL) {
    if (*first->name == '/')
      first->fd = AT_FDCWD;
    if (second && *second->name == '/')
      second->fd = AT_FDCWD;
    return 0;
  }
#endif

  struct __wasilibc_path *a = uses_cwd(first) ? first : NULL;
  struct __wasilibc_path *b = uses_cwd(second) ? second : NULL;
#ifdef __wasip1__
  if ((a || b) && __wasilibc_absolutize && __wasilibc_absolutize(a, b))
#else
  if ((a || b) && __wasilibc_absolutize(a, b))
#endif
    return -1;

  // Absolute names ignore the supplied dirfd. Keep explicit relative dirfds.
  if (*first->name == '/')
    a = first;
  if (second && *second->name == '/')
    b = second;
  if (!a && !b)
    return 0;

  lock_populated();
  int result = resolve_locked(a);
  if (!result)
    result = resolve_locked(b);
  unlock_preopens();
  return result;
}

void __wasilibc_populate_preopens(void) {
  // Fast path: If the preopens are already initialized, do nothing.
  if (preopens_populated) {
    return;
  }

  lock_preopens();

  // Check whether another thread initialized the preopens already.
  if (preopens_populated) {
    unlock_preopens();
    return;
  }

#if defined(__wasip1__)
  // Skip stdin, stdout, and stderr, and count up until we reach an invalid
  // file descriptor.
  for (__wasi_fd_t fd = 3; fd != 0; ++fd) {
    __wasi_prestat_t prestat;
    __wasi_errno_t ret = __wasi_fd_prestat_get(fd, &prestat);
    if (ret == __WASI_ERRNO_BADF || ret == __WASI_ERRNO_INVAL) {
      // An inherited descriptor can occupy a slot without being a preopen.
      // Probe it separately: BADF means the scan reached the first empty slot,
      // while success means there is another open descriptor to skip.
      __wasi_fdstat_t fdstat;
      ret = __wasi_fd_fdstat_get(fd, &fdstat);
      if (ret == __WASI_ERRNO_BADF)
        break;
      if (ret != __WASI_ERRNO_SUCCESS)
        goto oserr;
      continue;
    }
    if (ret != __WASI_ERRNO_SUCCESS)
      goto oserr;
    if (prestat.tag == __WASI_PREOPENTYPE_DIR) {
      char *prefix = malloc(prestat.u.dir.pr_name_len + 1);
      if (prefix == NULL)
        goto software;

      // TODO: Remove the cast on `prefix` once the witx is updated with
      // char8 support.
      ret = __wasi_fd_prestat_dir_name(fd, (uint8_t *)prefix,
                                       prestat.u.dir.pr_name_len);
      if (ret != __WASI_ERRNO_SUCCESS)
        goto oserr;
      prefix[prestat.u.dir.pr_name_len] = '\0';

      int r = internal_register_preopened_fd_unlocked(fd, prefix);
      free(prefix);
      if (r != 0)
        goto software;
    }
  }
#elif defined(__wasip2__) || defined(__wasip3__)
  filesystem_preopens_list_tuple2_own_descriptor_string_t preopens;
  filesystem_preopens_get_directories(&preopens);

  for (size_t i = 0; i < preopens.len; ++i) {
    filesystem_preopens_tuple2_own_descriptor_string_t name_and_descriptor =
        preopens.ptr[i];
    char *prefix = strndup((const char *)name_and_descriptor.f1.ptr,
                           name_and_descriptor.f1.len);
#ifdef __wasip2__
    wasip2_string_free(&name_and_descriptor.f1);
#else
    wasip3_string_free(&name_and_descriptor.f1);
#endif
    if (prefix == NULL) {
      filesystem_descriptor_drop_own(name_and_descriptor.f0);
      goto software;
    }
    int r =
        internal_register_preopened_fd_unlocked(name_and_descriptor.f0, prefix);
    free(prefix);
    if (r != 0)
      goto software;
  }
  // Names are freed above; descriptors now belong to the table.
  if (preopens.len > 0)
    free(preopens.ptr);

#else
#error "Unknown WASI version"
#endif

  // Preopens are now initialized.
  preopens_populated = true;

  unlock_preopens();

  return;
#ifdef __wasip1__
oserr:
  _Exit(EX_OSERR);
#endif
software:
  _Exit(EX_SOFTWARE);
}

void __wasilibc_reset_preopens(void) {
  lock_preopens();

  for (size_t i = 0; i < num_preopens; ++i) {
    free(preopens[i].prefix);
    if (!retired(&preopens[i]))
      preopen_state_close(&preopens[i].state);
  }
  free(preopens);

  preopens_populated = false;
  preopens = NULL;
  num_preopens = 0;
  preopen_capacity = 0;

  assert_invariants();

#ifndef __wasip1__
  descriptor_table_clear();
#endif

  unlock_preopens();
}
#elif defined(__webp2__)
void __wasilibc_populate_preopens(void) {
  WASILIBC_LOG_UNSUPPORTED("__wasilibc_populate_preopens");
}

void __wasilibc_reset_preopens(void) {
  WASILIBC_LOG_UNSUPPORTED("__wasilibc_reset_preopens");
}
#else
#error "Unknown WASI version"
#endif
