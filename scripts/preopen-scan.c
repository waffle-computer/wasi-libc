#include <assert.h>
#include <string.h>
#include <sysexits.h>
#include <wasi/api.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/libc.h>

enum slot { OPEN_INVAL = 3, OPEN_BADF, MOUNT, HOLE, SPARSE };
enum fault { NORMAL, PRESTAT, FDSTAT };
static enum fault fault;
static int probes;
static __wasi_errno_t hole_error;

__wasi_errno_t __wrap___wasi_fd_prestat_get(__wasi_fd_t fd,
                                            __wasi_prestat_t *out) {
  assert(fd < SPARSE);
  if (fault == PRESTAT)
    return __WASI_ERRNO_IO;
  if (fd == OPEN_INVAL)
    return __WASI_ERRNO_INVAL;
  if (fd == OPEN_BADF)
    return __WASI_ERRNO_BADF;
  if (fd == HOLE)
    return hole_error;
  assert(fd == MOUNT);
  out->tag = __WASI_PREOPENTYPE_DIR;
  out->u.dir.pr_name_len = strlen("/mount");
  return 0;
}

__wasi_errno_t __wrap___wasi_fd_prestat_dir_name(__wasi_fd_t fd, uint8_t *name,
                                                 __wasi_size_t len) {
  assert(fd == MOUNT && len == strlen("/mount"));
  memcpy(name, "/mount", len);
  return 0;
}

__wasi_errno_t __wrap___wasi_fd_fdstat_get(__wasi_fd_t fd,
                                           __wasi_fdstat_t *out) {
  if (fault == FDSTAT)
    return __WASI_ERRNO_IO;
  assert(fd == OPEN_INVAL || fd == OPEN_BADF || fd == HOLE);
  probes++;
  return fd == HOLE ? __WASI_ERRNO_BADF : 0;
}

static void scan(__wasi_errno_t error) {
  const char *prefix, *relative;
  probes = 0;
  hole_error = error;
  __wasilibc_reset_preopens();
  assert(__wasilibc_find_abspath("/mount/a", &prefix, &relative) == MOUNT);
  assert(probes == 3 && !strcmp(relative, "a"));
}

int main(int argc, char **argv) {
  if (argc == 2 && !strcmp(argv[1], "prestat"))
    fault = PRESTAT;
  if (argc == 2 && !strcmp(argv[1], "fdstat"))
    fault = FDSTAT;
  scan(__WASI_ERRNO_INVAL);
  scan(__WASI_ERRNO_BADF);
  return 0;
}
