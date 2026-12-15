#define _GNU_SOURCE
#define _WASI_EMULATED_MMAN
#include <errno.h>
#include <string.h>
#include <sys/mman.h>
#include <wasi/waffle_posix.h>

/* Linux reserves six bytes of the file name for "memfd:". */
#define MEMFD_NAME_MAX 249

int memfd_create(const char *name, unsigned flags) {
  if (!name) {
    errno = EFAULT;
    return -1;
  }
  size_t len = strnlen(name, MEMFD_NAME_MAX + 1);
  if (len > MEMFD_NAME_MAX ||
      (flags & ~(MFD_CLOEXEC | MFD_ALLOW_SEALING | MFD_HUGETLB |
                 MFD_NOEXEC_SEAL | MFD_EXEC))) {
    errno = EINVAL;
    return -1;
  }

  uint32_t fd;
  __wasi_errno_t error = ENOSYS;
  if (__waffle_memfd_create_hook)
    error = __waffle_memfd_create_hook(name, len, flags, &fd);
  if (error) {
    errno = error;
    return -1;
  }
  return (int)fd;
}
