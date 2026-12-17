# Sourced by smoke-test-sysroot.sh. Checks:
# - with waffle-process.o, ppoll and pselect with a mask wait in runtime_proc.ppoll under that mask
#   without signals 32 to 34, also with nothing to watch, and without one in poll_oneoff. poll and
#   ppoll with nothing to watch and no timeout hold a clock that never fires, a timeout past
#   64-bit nanoseconds is clamped, and select carries a second or more of microseconds into its
#   seconds. On wasm32-wasip1-threads a pending cancel ends a wait before it starts, and one that
#   arrives during it acts only on EINTR. With WASMTIME set the guest runs against stand-ins for
#   both imports;
# - a profile program that calls only poll and select does not import runtime_proc.ppoll;
# - a stock link imports nothing from runtime_proc, ignores the mask and fails with ENOTSUP when
#   nothing could end the wait.
check_ppoll_mask() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=() info call
  if [[ -n ${WASMTIME:-} ]]; then
    engine=("$WASMTIME" run -W unknown-imports-trap=y)
    if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  fi

  local record_wait=-Wl,--wrap=__imported_wasi_snapshot_preview1_poll_oneoff
  local wraps=("$record_wait")
  for call in __waffle_rp_ppoll __waffle_runtime_sigsuspend; do wraps+=("-Wl,--wrap=$call"); done
  "${cc[@]}" "${wraps[@]}" "$repo_root/scripts/ppoll-mask.c" "$libdir/waffle-process.o" \
    -o "$work/ppoll-mask.wasm"
  "${cc[@]}" "$record_wait" "$repo_root/scripts/ppoll-mask-stock.c" \
    -o "$work/ppoll-mask-stock.wasm"
  if grep -E '^IMPORT=runtime_proc\.' <<< "$(inspect_wasm "$work/ppoll-mask-stock.wasm")"; then
    echo "FAIL: a stock ppoll and pselect import runtime_proc" >&2
    exit 1
  fi
  if [[ -n ${WASMTIME:-} ]]; then
    diff -u <(echo 'ppoll mask ok') <("${engine[@]}" "$work/ppoll-mask.wasm")
    diff -u <(echo 'ppoll mask stock ok') <("${engine[@]}" "$work/ppoll-mask-stock.wasm")
  fi

  "${cc[@]}" "$record_wait" "$repo_root/scripts/ppoll-mask-stock.c" "$libdir/waffle-process.o" \
    -o "$work/ppoll-mask-profile.wasm"
  info=$(inspect_wasm "$work/ppoll-mask-profile.wasm")
  if ! grep -Fxq 'IMPORT=runtime_proc.ppoll:(i32,i32,i32,i32,i32)->(i32)' <<< "$info"; then
    echo "FAIL: the profile link of ppoll is missing runtime_proc.ppoll" >&2
    exit 1
  fi
  "${cc[@]}" -x c - -x none "$libdir/waffle-process.o" -o "$work/ppoll-unmasked.wasm" <<'C'
#include <poll.h>
#include <sys/select.h>
int main(void) {
  struct timeval zero = {0, 0};
  return poll(0, 0, 0) || select(0, 0, 0, 0, &zero);
}
C
  if grep -Fq 'IMPORT=runtime_proc.ppoll:' <<< "$(inspect_wasm "$work/ppoll-unmasked.wasm")"; then
    echo "FAIL: poll and select import runtime_proc.ppoll" >&2
    exit 1
  fi
}

check_ppoll_mask
