# Sourced by smoke-test-sysroot.sh. SIGRTMIN, SIGRTMAX and syscall need no host import and run
# on a stock engine. sigqueue links from libc.a alone and imports runtime_proc.sigqueue, plus the
# runtime_proc.signal that keep_abort_linked() retains through waffle-abort.o; it never imports
# claim_signal, kill or sigtimedwait.
# The raw siginfo record is the one runtime_proc.claim_signal and sigtimedwait fill.
check_rt_signals() {
  local compile=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror)
  local cc=("${compile[@]}" -Wl,--fatal-warnings)
  local engine=("${WASMTIME:-}" run)
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  "${cc[@]}" "$repo_root/scripts/rt-signals.c" -o "$work/rt-signals.wasm"
  if grep -q '^IMPORT=runtime_proc\.' <<< "$(inspect_wasm "$work/rt-signals.wasm")"; then
    echo "FAIL: SIGRTMIN, SIGRTMAX or syscall imported runtime_proc" >&2
    exit 1
  fi
  if [[ -n ${WASMTIME:-} ]]; then
    diff -u <(echo 'rt signals ok') <("${engine[@]}" "$work/rt-signals.wasm")
  fi

  if "${compile[@]}" -std=c11 -D_POSIX_C_SOURCE=200809L -fsyntax-only -x c - \
      2> "$work/syscall-posix.err" <<'C'
#include <unistd.h>
long probe(void) { return syscall(0); }
C
  then
    echo "FAIL: strict POSIX <unistd.h> declares syscall" >&2
    exit 1
  fi
  if ! grep -q "undeclared function 'syscall'" "$work/syscall-posix.err"; then
    cat "$work/syscall-posix.err" >&2
    exit 1
  fi

  "${cc[@]}" -x c - -o "$work/sigqueue.wasm" <<'C'
#include <signal.h>
#define INIT_PID 1
#define QUEUED_VALUE 7
int main(void) {
  union sigval value = {.sival_int = QUEUED_VALUE};
  return sigqueue(INIT_PID, SIGRTMIN, value);
}
C
  local queue_imports
  queue_imports=$(inspect_wasm "$work/sigqueue.wasm" | grep '^IMPORT=runtime_proc\.' || true)
  if ! grep -Fxq 'IMPORT=runtime_proc.sigqueue:(i32,i32,i32)->(i32)' <<< "$queue_imports" ||
      grep -Eq '^IMPORT=runtime_proc\.(claim_signal|kill|sigtimedwait):' <<< "$queue_imports"; then
    echo "FAIL: sigqueue imports:" >&2
    printf '%s\n' "$queue_imports" >&2
    exit 1
  fi

  "${compile[@]}" -fsyntax-only -x c - <<'C'
#include <stddef.h>
#include <wasi/waffle_siginfo.h>
#define FIELD_BYTES 4
_Static_assert(sizeof(struct waffle_raw_siginfo) == WAFFLE_RAW_SIGINFO_SIZE, "record size");
_Static_assert(WAFFLE_RAW_SIGINFO_SIZE == 6 * FIELD_BYTES, "a size programs already reserve");
_Static_assert(offsetof(struct waffle_raw_siginfo, code) == 0 * FIELD_BYTES, "code");
_Static_assert(offsetof(struct waffle_raw_siginfo, pid) == 1 * FIELD_BYTES, "pid");
_Static_assert(offsetof(struct waffle_raw_siginfo, status) == 2 * FIELD_BYTES, "status");
_Static_assert(offsetof(struct waffle_raw_siginfo, val_lo) == 3 * FIELD_BYTES, "val_lo");
_Static_assert(offsetof(struct waffle_raw_siginfo, val_hi) == 4 * FIELD_BYTES, "val_hi");
_Static_assert(offsetof(struct waffle_raw_siginfo, overrun) == 5 * FIELD_BYTES, "overrun");
C

  # The sender of each kind of signal, in a handler and in sigwaitinfo, from a scripted kernel.
  "${cc[@]}" -Wl,--wrap=__waffle_runtime_claim_signal,--wrap=__waffle_runtime_signal \
    -Wl,--wrap=__waffle_runtime_signal_mask,--wrap=__waffle_runtime_sigtimedwait \
    "$repo_root/scripts/siginfo-sender.c" -o "$work/siginfo-sender.wasm"
  if [[ -n ${WASMTIME:-} ]]; then
    diff -u <(echo 'siginfo sender ok') \
      <("${engine[@]}" -W unknown-imports-trap=y "$work/siginfo-sender.wasm")
  fi
}

check_rt_signals
