#ifndef __wasi_waffle_siginfo_h
#define __wasi_waffle_siginfo_h

#include <stdint.h>

/*
 * The record Waffle's runtime_proc.claim_signal and runtime_proc.sigtimedwait write for one
 * claimed signal (Waffle's docs/host-abi.md is the contract). libc turns it into a siginfo_t.
 * The kernel writes WAFFLE_RAW_SIGINFO_SIZE bytes. The record never grows: a program that is
 * already built reserves exactly this size, so a longer write would overwrite its stack.
 */
struct waffle_raw_siginfo {
  int32_t code;     /* si_code */
  int32_t pid;      /* sender pid, or the timer id for SI_TIMER */
  int32_t status;   /* CLD_* status */
  uint32_t val_lo;  /* union sigval, low word */
  uint32_t val_hi;  /* sender uid, or the high word of union sigval for SI_TIMER */
  int32_t overrun;  /* SI_TIMER overrun */
};

#define WAFFLE_RAW_SIGINFO_SIZE 24

#endif
