#ifndef __wasi_waffle_tty_h
#define __wasi_waffle_tty_h

// Waffle's POSIX TTY hooks over runtime_proc.tty_{openpt,open_peer,ioctl}.
// waffle-tty-hooks.o (pulled from libc.a by waffle-process.o) defines strong hooks.
// Plain WASI links leave them null and import nothing from runtime_proc.

#include <stdint.h>

#define __WAFFLE_TTY_OPEN_CLOEXEC 1u
#define __WAFFLE_TTY_OPEN_NONBLOCK 2u
#define __WAFFLE_TTY_OPEN_NOCTTY 4u
#define __WAFFLE_TTY_OPEN_RDONLY 8u
#define __WAFFLE_TTY_OPEN_WRONLY 16u

#ifdef __WAFFLE_TTY_HOOKS_DEFINED
#define __WAFFLE_TTY_HOOK
#else
#define __WAFFLE_TTY_HOOK __attribute__((__weak__))
#endif

__WAFFLE_TTY_HOOK extern int32_t __waffle_tty_openpt_hook(uint32_t flags,
                                                          int32_t *out_fd);
__WAFFLE_TTY_HOOK extern int32_t __waffle_tty_open_peer_hook(int32_t master_fd,
                                                             uint32_t flags,
                                                             int32_t *out_fd);
__WAFFLE_TTY_HOOK extern int32_t __waffle_tty_ioctl_hook(int32_t fd,
                                                         uint32_t request,
                                                         uint32_t arg);

#endif
