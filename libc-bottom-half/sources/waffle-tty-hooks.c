#if defined(__wasip1__)
// Strong TTY hook definitions pulled from libc.a when waffle-process.o is linked.
// Plain WASI links leave out this object and its runtime_proc.tty_* imports.
#define __WAFFLE_TTY_HOOKS_DEFINED
#include <errno.h>
#include <stdint.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_tty.h>

#define RUNTIME_PROC(name) \
  __attribute__((import_module("runtime_proc"), import_name(name)))

RUNTIME_PROC("tty_openpt") extern int32_t
__waffle_rp_tty_openpt(uint32_t flags, int32_t *out_fd);
RUNTIME_PROC("tty_open_peer") extern int32_t
__waffle_rp_tty_open_peer(int32_t master_fd, uint32_t flags, int32_t *out_fd);
RUNTIME_PROC("tty_ioctl") extern int32_t
__waffle_rp_tty_ioctl(int32_t fd, uint32_t request, uint32_t arg);

int32_t __waffle_tty_openpt_hook(uint32_t flags, int32_t *out_fd) {
  return __waffle_rp_tty_openpt(flags, out_fd);
}

int32_t __waffle_tty_open_peer_hook(int32_t master_fd, uint32_t flags,
                                    int32_t *out_fd) {
  return __waffle_rp_tty_open_peer(master_fd, flags, out_fd);
}

// Also tcdrain's block (wasi/waffle_cancel.h).
int32_t __waffle_tty_ioctl_hook(int32_t fd, uint32_t request, uint32_t arg) {
  return WAFFLE_CANCEL_WINDOW(-EINTR, __waffle_rp_tty_ioctl(fd, request, arg));
}
#endif
