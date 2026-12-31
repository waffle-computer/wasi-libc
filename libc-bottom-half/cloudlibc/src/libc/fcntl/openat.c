// Copyright (c) 2015-2016 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <wasi/api.h>
#include <wasi/libc.h>
#include <wasi/report-error.h>
#include <wasi/waffle_cancel.h>

#if defined(__wasip2__) || defined(__wasip3__)
#include <stddefer.h>
#include <wasi/file.h>
#include <wasi/descriptor_table.h>
#include <wasi/file_utils.h>
#include <common/errors.h>
#endif

#ifdef __wasip1__
static_assert(O_APPEND == __WASI_FDFLAGS_APPEND, "Value mismatch");
static_assert(O_DSYNC == __WASI_FDFLAGS_DSYNC, "Value mismatch");
static_assert(O_NONBLOCK == __WASI_FDFLAGS_NONBLOCK, "Value mismatch");
static_assert(O_RSYNC == __WASI_FDFLAGS_RSYNC, "Value mismatch");
static_assert(O_SYNC == __WASI_FDFLAGS_SYNC, "Value mismatch");

static_assert(O_CREAT >> 12 == __WASI_OFLAGS_CREAT, "Value mismatch");
static_assert(O_DIRECTORY >> 12 == __WASI_OFLAGS_DIRECTORY, "Value mismatch");
static_assert(O_EXCL >> 12 == __WASI_OFLAGS_EXCL, "Value mismatch");
static_assert(O_TRUNC >> 12 == __WASI_OFLAGS_TRUNC, "Value mismatch");
#endif

#ifdef __wasip1__
#include <stdbool.h>
#include <wasi/waffle_posix.h>

static int openat_p1(int fd, const char *path, int oflag, bool with_mode,
                     mode_t mode);

// Waffle: O_PATH shares O_SEARCH's bit, and O_EXEC opens path-only as well, as
// all three are O_PATH in musl on Linux. A path-only open keeps only these
// flags, as Linux's O_PATH_FLAGS does, before any other flag is looked at.
#define PATH_ONLY_OFLAGS (O_PATH | O_EXEC)
#define PATH_ONLY_KEPT (O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)

// The flags Preview 1 defines. Its oflags sit 12 bits up in a libc open flag,
// and Waffle's private path_open_mode bits sit right above them, so only these
// may reach the host.
#define PREVIEW1_FDFLAGS                                                       \
  (__WASI_FDFLAGS_APPEND | __WASI_FDFLAGS_DSYNC | __WASI_FDFLAGS_NONBLOCK |    \
   __WASI_FDFLAGS_RSYNC | __WASI_FDFLAGS_SYNC)
#define PREVIEW1_OFLAGS                                                        \
  (__WASI_OFLAGS_CREAT | __WASI_OFLAGS_DIRECTORY | __WASI_OFLAGS_EXCL |        \
   __WASI_OFLAGS_TRUNC)
#define PREVIEW1_OFLAGS_SHIFT 12
// Every right that a file or a directory can have. Accepting a connection, the
// last right, is for sockets: a host may refuse an open that asks for it.
#define PREVIEW1_FILE_RIGHTS (__WASI_RIGHTS_SOCK_ACCEPT - 1)
#define WAFFLE_PRIVATE_OFLAGS                                                  \
  (__WAFFLE_OFLAGS_NOCTTY | __WAFFLE_OFLAGS_WRITE | __WAFFLE_OFLAGS_CLOEXEC |  \
   __WAFFLE_OFLAGS_PATH)
static_assert((PREVIEW1_OFLAGS & WAFFLE_PRIVATE_OFLAGS) == 0,
              "Waffle's private oflags overlap Preview 1's");

// Every flag libc defines. Linux ignores unknown open flags, but here they
// would reach the host as Preview 1 or Waffle bits, so they fail with EINVAL.
#define KNOWN_OPEN_FLAGS                                                       \
  (PREVIEW1_FDFLAGS | (PREVIEW1_OFLAGS << PREVIEW1_OFLAGS_SHIFT) |             \
   O_NOFOLLOW | O_EXEC | O_RDONLY | O_SEARCH | O_WRONLY | O_CLOEXEC |          \
   O_NOCTTY)

// Add the rights an access mode grants to `max`. Linux's O_RDONLY is 0, and
// code written for it passes no access mode bits at all for a read-only open,
// so access mode 0 is O_RDONLY.
static bool add_access_rights(int oflag, __wasi_rights_t *max) {
  int access = oflag & O_ACCMODE;
  if (access == 0)
    access = O_RDONLY;
  switch (access) {
    case O_RDONLY:
    case O_RDWR:
    case O_WRONLY:
      if ((access & O_RDONLY) != 0)
        *max |= __WASI_RIGHTS_FD_READ | __WASI_RIGHTS_FD_READDIR;
      if ((access & O_WRONLY) != 0)
        *max |= __WASI_RIGHTS_FD_DATASYNC | __WASI_RIGHTS_FD_WRITE |
                __WASI_RIGHTS_FD_ALLOCATE | __WASI_RIGHTS_FD_FILESTAT_SET_SIZE;
      return true;
    default:
      return false;
  }
}

// Creation uses 0666, as in __wasilibc_open_nomode. Other opens have no mode.
int __wasilibc_nocwd_openat_nomode(int fd, const char *path, int oflag) {
  mode_t mode = (oflag & O_CREAT) != 0 ? 0666 : 0;
  return __waffle_nocwd_openat_mode(fd, path, oflag, mode);
}

// __wasi_path_open as an open's block: a FIFO open waits for its peer, and
// open and openat are cancellation points.
static __wasi_errno_t open_block(__wasi_fd_t fd, __wasi_lookupflags_t dirflags,
                                 const char *path, __wasi_oflags_t oflags,
                                 __wasi_rights_t fs_rights_base,
                                 __wasi_rights_t fs_rights_inheriting,
                                 __wasi_fdflags_t fdflags, __wasi_fd_t *opened) {
  size_t path_len = strlen(path);
  return WAFFLE_CANCEL_WINDOW(
      __WASI_ERRNO_INTR,
      __imported_wasi_snapshot_preview1_path_open(
          (int32_t)fd, dirflags, (int32_t)path, (int32_t)path_len, oflags,
          fs_rights_base, fs_rights_inheriting, fdflags, (int32_t)opened));
}

// Waffle: a creating open asks `mode` through the profile's hook; the kernel
// applies the process umask and creates the file with that mode in one step.
int __waffle_nocwd_openat_mode(int fd, const char *path, int oflag,
                               mode_t mode) {
  return openat_p1(fd, path, oflag, (oflag & O_CREAT) != 0, mode);
}

static int openat_p1(int fd, const char *path, int oflag, bool with_mode,
                     mode_t mode) {
  bool path_only = (oflag & PATH_ONLY_OFLAGS) != 0;
  if (path_only) {
    oflag &= PATH_ONLY_KEPT;
    with_mode = false;
    mode = 0;
  }
  if ((oflag & ~KNOWN_OPEN_FLAGS) != 0) {
    errno = EINVAL;
    return -1;
  }
#else
int __wasilibc_nocwd_openat_nomode(int fd, const char *path, int oflag) {
#endif
#if defined(__wasip1__)
  // Compute rights corresponding with the access modes provided.
  // Attempt to obtain all rights, except the ones that contradict the
  // access mode provided to openat(). A path-only open asks for none of the
  // data rights.
  __wasi_rights_t max =
      ~(__WASI_RIGHTS_FD_DATASYNC | __WASI_RIGHTS_FD_READ |
        __WASI_RIGHTS_FD_WRITE | __WASI_RIGHTS_FD_ALLOCATE |
        __WASI_RIGHTS_FD_READDIR | __WASI_RIGHTS_FD_FILESTAT_SET_SIZE);
  if (!path_only && !add_access_rights(oflag, &max)) {
    errno = EINVAL;
    return -1;
  }

  // A plain Preview 1 host refuses rights that the directory does not pass on,
  // so ask for no more than those. Waffle's kernel gives an open what it asks
  // for, and looks at the directory itself.
  __wasi_errno_t error;
  __wasi_rights_t passed_on = PREVIEW1_FILE_RIGHTS;
  if (!__waffle_path_open_hook) {
    __wasi_fdstat_t fsb_cur;
    error = __wasi_fd_fdstat_get(fd, &fsb_cur);
    if (error != 0) {
      errno = error;
      return -1;
    }
    passed_on = fsb_cur.fs_rights_inheriting;
  }

  // Path lookup properties.
  __wasi_lookupflags_t lookup_flags = 0;
  if ((oflag & O_NOFOLLOW) == 0)
    lookup_flags |= __WASI_LOOKUPFLAGS_SYMLINK_FOLLOW;

  // Open file with appropriate rights.
  __wasi_fdflags_t fs_flags = oflag & PREVIEW1_FDFLAGS;
  __wasi_rights_t fs_rights_base = max & passed_on;
  __wasi_rights_t fs_rights_inheriting = passed_on;
  __wasi_fd_t newfd;
  __wasi_oflags_t base_oflags =
      (__wasi_oflags_t)((oflag >> PREVIEW1_OFLAGS_SHIFT) & PREVIEW1_OFLAGS);
  // A sibling can spawn before another import sets FD_CLOEXEC. Request
  // the flag at installation, including on a read-only open.
  bool cloexec = (oflag & O_CLOEXEC) != 0;
  bool want_noctty = (oflag & O_NOCTTY) != 0;
  // Waffle: an open for writing tells the host so, which refuses a directory
  // with EISDIR in the same lookup.
  bool want_write = (oflag & O_WRONLY) != 0;
  __wasi_oflags_t hook_oflags =
      base_oflags | (want_noctty ? __WAFFLE_OFLAGS_NOCTTY : 0) |
      (want_write ? __WAFFLE_OFLAGS_WRITE : 0) |
      (cloexec ? __WAFFLE_OFLAGS_CLOEXEC : 0) |
      (path_only ? __WAFFLE_OFLAGS_PATH : 0);
  // Once the hook runs, the host's errno is final, ENOSYS included: a plain
  // Preview 1 open after a refusal could open a directory for writing. Without
  // the hook, a path-only open is a Preview 1 open without data rights.
  if ((path_only || with_mode || want_noctty || want_write || cloexec) &&
      __waffle_path_open_hook)
    error = __waffle_path_open_hook(fd, lookup_flags, path, hook_oflags,
                                    fs_rights_base, fs_rights_inheriting,
                                    fs_flags, mode & 07777, &newfd);
  else
    error = open_block(fd, lookup_flags, path, base_oflags, fs_rights_base,
                       fs_rights_inheriting, fs_flags, &newfd);
  if (error != 0) {
    errno = error;
    return -1;
  }
  return newfd;
#elif defined(__wasip2__) || defined(__wasip3__)
  // Set up path flags
  filesystem_path_flags_t lookup_flags = 0;
  if ((oflag & O_NOFOLLOW) == 0)
    lookup_flags |= FILESYSTEM_PATH_FLAGS_SYMLINK_FOLLOW;

  // Set up open flags
  filesystem_open_flags_t open_flags = 0;
  if ((oflag & O_CREAT) != 0)
      open_flags |= FILESYSTEM_OPEN_FLAGS_CREATE;
  if ((oflag & O_DIRECTORY) != 0)
      open_flags |= FILESYSTEM_OPEN_FLAGS_DIRECTORY;
  if ((oflag & O_EXCL) != 0)
      open_flags |= FILESYSTEM_OPEN_FLAGS_EXCLUSIVE;
  if ((oflag & O_TRUNC) != 0)
      open_flags |= FILESYSTEM_OPEN_FLAGS_TRUNCATE;

  // Set up descriptor flags
  filesystem_descriptor_flags_t fs_flags = 0;

  switch (oflag & O_ACCMODE) {
    case O_RDONLY:
    case O_RDWR:
    case O_WRONLY:
      if ((oflag & O_RDONLY) != 0) {
        fs_flags |= FILESYSTEM_DESCRIPTOR_FLAGS_READ;
      }
      if ((oflag & O_WRONLY) != 0) {
        fs_flags |= FILESYSTEM_DESCRIPTOR_FLAGS_WRITE | FILESYSTEM_DESCRIPTOR_FLAGS_MUTATE_DIRECTORY;
      }
      break;
    case O_EXEC:
      break;
    case O_SEARCH:
      break;
    default:
      errno = EINVAL;
      return -1;
  }

  if ((oflag & O_SYNC) != 0)
    fs_flags |= FILESYSTEM_DESCRIPTOR_FLAGS_FILE_INTEGRITY_SYNC;
  if ((oflag & O_DSYNC) != 0)
    fs_flags |= FILESYSTEM_DESCRIPTOR_FLAGS_DATA_INTEGRITY_SYNC;
  if ((oflag & O_RSYNC) != 0)
    fs_flags |= FILESYSTEM_DESCRIPTOR_FLAGS_REQUESTED_WRITE_SYNC;

  // Translate the file descriptor to an internal handle
  filesystem_borrow_descriptor_t file_handle;
  descriptor_table_entry_t entry;
  if (fd_to_file_handle(fd, &entry, &file_handle) < 0)
    return -1;
  defer descriptor_table_entry_dec(entry);

  // Construct a WASI string for the path
  wasi_string_t wasi_path;
  if (wasi_string_from_c(path, &wasi_path) < 0)
    return -1;

  // Open the file, yielding a new handle
  filesystem_own_descriptor_t new_handle;
  filesystem_error_code_t error_code;
  bool ok = filesystem_method_descriptor_open_at(file_handle,
                                                 lookup_flags,
                                                 &wasi_path,
                                                 open_flags,
                                                 fs_flags,
                                                 &new_handle,
                                                 &error_code);
  if (!ok) {
    translate_error(&error_code);
    return -1;
  }

  // Update the descriptor table with the new handle
  return __wasilibc_add_file(new_handle, oflag);
#elif defined(__webp2__)
  (void)fd;
  (void)path;
  WASILIBC_LOG_UNSUPPORTED("__wasilibc_nocwd_openat_nomode");
  errno = (oflag & O_CREAT) ? EACCES : ENOENT;
  return -1;
#else
# error "Unsupported WASI version"
#endif
}
