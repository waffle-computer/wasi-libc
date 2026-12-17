// sigsuspend over Waffle's runtime_proc.sigsuspend import.
//
// Its own archive member, because it links main's exit mask
// (wasi/waffle_exit_mask.h), which pause, raise and the rest of
// waffle-signal-ops.c must not.

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <wasi/waffle_exit_mask.h>
#include <wasi/waffle_reserved_signals.h>

// Defined in waffle-signal-ops.c with pause.
__attribute__((__visibility__("hidden"))) int
__waffle_suspend_point(const uint64_t *mask, uint32_t mask_len);

WAFFLE_LINK_EXIT_MASK(__waffle_sigsuspend_block_exit_link);

int sigsuspend(const sigset_t *mask) {
  if (!mask) {
    errno = EFAULT;
    return -1;
  }
  uint64_t bits = __waffle_application_sigset(mask);
  return __waffle_suspend_point(&bits, (uint32_t)sizeof bits);
}
