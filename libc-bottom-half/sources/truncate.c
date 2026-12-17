#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <wasi/libc.h>
#include <wasi/waffle_cancel.h>
#ifdef __wasip1__
#include <wasi/waffle_posix.h>
#endif

// Linux refuses a negative length before it looks the path up. Under Waffle's
// profile the host truncates by path and its answer is final, so a FIFO or other
// non-regular file fails with EINVAL and is never opened. Only a link without
// the hook opens the file and calls ftruncate.
int truncate(const char *path, off_t length) {
  if (length < 0) {
    errno = EINVAL;
    return -1;
  }
#ifdef __wasip1__
  int routed = __waffle_truncate(path, length);
  if (routed != 1)
    return routed;
#endif

  int fd = __wasilibc_open_nomode(path, O_WRONLY | O_CLOEXEC | O_NOCTTY);
  if (fd < 0)
    return -1;

  int result = ftruncate(fd, length);
  if (result != 0) {
    int save_errno = errno;
    (void)__close_nocancel(fd);
    errno = save_errno;
    return -1;
  }

  return __close_nocancel(fd);
}
