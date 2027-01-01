# Sourced by smoke-test-sysroot.sh. poll, ppoll and select keep only a short list on the stack,
# which has 64 KiB here. A longer one comes from malloc, also in a handler, and goes back when the
# wait ends, is interrupted or is canceled. Every allocation of the guest and of libc is counted.
check_poll_lists() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -fno-builtin
    -I "$repo_root/libc-bottom-half/headers/private"
    -Wl,--wrap=__imported_wasi_snapshot_preview1_poll_oneoff
    -Wl,--wrap=malloc,--wrap=free,--wrap=sbrk
    -Wl,-z,stack-size=65536 -Wl,--max-memory=67108864,--fatal-warnings)
  local engine=("${WASMTIME:-}" run) parts=(main both handler limits) part
  if [[ $target == *-threads ]]; then
    cc+=(-pthread -Wl,--import-memory,--export-memory,--shared-memory)
    engine=("${WASMTIME_THREADS:-}" run -S threads -W threads=y,shared-memory=y,exceptions=y)
    parts+=(thread cancel)
  fi
  "${cc[@]}" "$repo_root/scripts/poll-lists.c" -o "$work/poll-lists.wasm"
  "${cc[@]}" -DSTOCK "$repo_root/scripts/poll-lists.c" -o "$work/poll-lists-stock.wasm"
  if [[ -z ${engine[0]} ]]; then return; fi
  for part in "${parts[@]}"; do
    diff -u <(echo 'poll lists ok') <(timeout 60 "${engine[@]}" "$work/poll-lists.wasm" "$part")
  done
  diff -u <(echo 'poll lists ok') <(timeout 60 "${engine[@]}" "$work/poll-lists-stock.wasm" stock)
}

check_poll_lists
