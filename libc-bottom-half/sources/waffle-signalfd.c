// Waffle's Linux signalfd(2) wrapper over runtime_proc.signalfd.
// Compiled with -ffunction-sections into libc.a so guests that never call
// signalfd pull zero runtime_proc signalfd imports.
#define _GNU_SOURCE
#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-signalfd.c is only built for WASI preview 1"
#endif
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/signalfd.h>
#include <wasi/waffle_posix.h>

#define RUNTIME_PROC(name)                                                     \
  __attribute__((import_module("runtime_proc"), import_name(name)))

#define WAFFLE_SFD_CLOEXEC 1
#define WAFFLE_SFD_NONBLOCK 2

_Static_assert(sizeof(struct signalfd_siginfo) == 128,
               "struct signalfd_siginfo must be 128 bytes");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_signo) == 0,
               "ssi_signo offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_errno) == 4,
               "ssi_errno offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_code) == 8,
               "ssi_code offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_pid) == 12,
               "ssi_pid offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_uid) == 16,
               "ssi_uid offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_fd) == 20,
               "ssi_fd offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_tid) == 24,
               "ssi_tid offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_band) == 28,
               "ssi_band offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_overrun) == 32,
               "ssi_overrun offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_trapno) == 36,
               "ssi_trapno offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_status) == 40,
               "ssi_status offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_int) == 44,
               "ssi_int offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_ptr) == 48,
               "ssi_ptr offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_utime) == 56,
               "ssi_utime offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_stime) == 64,
               "ssi_stime offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_addr) == 72,
               "ssi_addr offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_addr_lsb) == 80,
               "ssi_addr_lsb offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_syscall) == 84,
               "ssi_syscall offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_call_addr) == 88,
               "ssi_call_addr offset mismatch");
_Static_assert(offsetof(struct signalfd_siginfo, ssi_arch) == 96,
               "ssi_arch offset mismatch");

RUNTIME_PROC("signalfd") extern int32_t
__waffle_rp_signalfd(int32_t fd, const uint64_t *mask, int32_t flags);

int signalfd(int fd, const sigset_t *mask, int flags) {
  if (mask == NULL) {
    errno = EFAULT;
    return -1;
  }
  if ((flags & ~(SFD_CLOEXEC | SFD_NONBLOCK)) != 0) {
    errno = EINVAL;
    return -1;
  }
  int32_t wire_flags = 0;
  if ((flags & SFD_CLOEXEC) != 0) wire_flags |= WAFFLE_SFD_CLOEXEC;
  if ((flags & SFD_NONBLOCK) != 0) wire_flags |= WAFFLE_SFD_NONBLOCK;
  uint64_t wire_mask = __waffle_pack_sigset(mask);
  int32_t rc = __waffle_rp_signalfd(fd, &wire_mask, wire_flags);
  if (rc < 0) {
    errno = -rc;
    return -1;
  }
  return (int)rc;
}
