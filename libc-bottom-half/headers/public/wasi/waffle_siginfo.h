#ifndef __wasi_waffle_siginfo_h
#define __wasi_waffle_siginfo_h

#include <stdint.h>

/*
 * The record Waffle's runtime_proc.claim_signal and runtime_proc.sigtimedwait write for one
 * claimed signal (Waffle's docs/host-abi.md is the contract). libc turns it into a siginfo_t.
 * The kernel writes WAFFLE_RAW_SIGINFO_SIZE bytes, so both sides change it together.
 */
struct waffle_raw_siginfo {
  int32_t code;     /* si_code */
  int32_t pid;      /* sender pid, or the timer id for SI_TIMER */
  int32_t status;   /* CLD_* status */
  uint32_t val_lo;  /* union sigval, low word */
  uint32_t val_hi;  /* union sigval, high word (zero on wasm32) */
  int32_t overrun;  /* SI_TIMER overrun */
  uint32_t uid;     /* sender uid */
};

#define WAFFLE_RAW_SIGINFO_SIZE 28

#endif
