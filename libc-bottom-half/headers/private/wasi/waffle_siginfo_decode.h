#ifndef __wasi_waffle_siginfo_decode_h
#define __wasi_waffle_siginfo_decode_h

#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <wasi/waffle_siginfo.h>

#define WAFFLE_RAW_SIGINFO_UID_OFFSET 24

_Static_assert(sizeof(struct waffle_raw_siginfo) == WAFFLE_RAW_SIGINFO_SIZE,
               "waffle_raw_siginfo size is the kernel's RAW_SIGINFO_BYTES");
_Static_assert(offsetof(struct waffle_raw_siginfo, uid) == WAFFLE_RAW_SIGINFO_UID_OFFSET,
               "the sender uid follows the 24-byte record it extends");
_Static_assert(sizeof(union sigval) == sizeof(uint32_t), "wasm32 union sigval is one word");

// One decoder for the handler and wait paths.
static inline void __waffle_siginfo_from_raw(siginfo_t *info, int signo,
                                             const struct waffle_raw_siginfo *raw) {
  memset(info, 0, sizeof *info);
  info->si_signo = signo;
  info->si_code = raw->code;
  if (raw->code == SI_TIMER) {
    info->si_timerid = raw->pid;
    info->si_overrun = raw->overrun;
    info->si_int = (int)raw->val_lo;
    return;
  }
  info->si_pid = raw->pid;
  info->si_uid = raw->uid;
  if (raw->code == SI_QUEUE) {
    info->si_int = (int)raw->val_lo;
    return;
  }
  info->si_status = raw->status;
}

#endif
