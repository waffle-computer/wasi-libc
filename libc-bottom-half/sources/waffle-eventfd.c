// Waffle's Linux eventfd(2) wrappers over runtime_proc.eventfd.
// Compiled with -ffunction-sections into libc.a so guests that never call
// eventfd/eventfd_read/eventfd_write pull zero runtime_proc eventfd imports.
#define _GNU_SOURCE
#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-eventfd.c is only built for WASI preview 1"
#endif
#include <errno.h>
#include <stdint.h>
#include <sys/eventfd.h>
#include <unistd.h>

#define RUNTIME_PROC(name)                                                     \
  __attribute__((import_module("runtime_proc"), import_name(name)))

#define WAFFLE_EFD_CLOEXEC 1
#define WAFFLE_EFD_NONBLOCK 2
#define WAFFLE_EFD_SEMAPHORE 4

RUNTIME_PROC("eventfd") extern int32_t
__waffle_rp_eventfd(uint32_t initval, int32_t flags);

int eventfd(unsigned int initval, int flags) {
  if ((flags & ~(EFD_SEMAPHORE | EFD_CLOEXEC | EFD_NONBLOCK)) != 0) {
    errno = EINVAL;
    return -1;
  }
  int32_t wire_flags = 0;
  if ((flags & EFD_CLOEXEC) != 0) wire_flags |= WAFFLE_EFD_CLOEXEC;
  if ((flags & EFD_NONBLOCK) != 0) wire_flags |= WAFFLE_EFD_NONBLOCK;
  if ((flags & EFD_SEMAPHORE) != 0) wire_flags |= WAFFLE_EFD_SEMAPHORE;
  int32_t rc = __waffle_rp_eventfd((uint32_t)initval, wire_flags);
  if (rc < 0) {
    errno = -rc;
    return -1;
  }
  return (int)rc;
}

int eventfd_read(int fd, eventfd_t *value) {
  if (!value) {
    errno = EFAULT;
    return -1;
  }
  ssize_t n = read(fd, value, sizeof(*value));
  if (n == (ssize_t)sizeof(*value)) return 0;
  if (n >= 0) errno = EINVAL;
  return -1;
}

int eventfd_write(int fd, eventfd_t value) {
  ssize_t n = write(fd, &value, sizeof(value));
  if (n == (ssize_t)sizeof(value)) return 0;
  if (n >= 0) errno = EINVAL;
  return -1;
}
