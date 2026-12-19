# Sourced by smoke-test-sysroot.sh. Use the real dispatcher and lock code
# with a scripted kernel, and link the two-thread guest for Waffle.
check_signal_locks() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--fatal-warnings -Wl,--max-memory=33554432)
  local engine=("${WASMTIME:-}" run -W unknown-imports-trap=y)
  local flags=()
  if [[ "$target" == *-threads ]]; then
    cc+=(-pthread)
    flags+=(-Wl,--wrap=__lock,--wrap=__unlock,--wrap=__tl_lock,--wrap=__tl_unlock
      -Wl,--wrap=__wasi_thread_spawn -D_WAFFLE_CONTINUATION_FORK
      -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false
      -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false
      "$libdir/waffle-continuation-fork.o" -lsetjmp)
    engine+=(-W threads=y,shared-memory=y,exceptions=y)
    local guest=(-Wl,--shared-memory,--import-memory,--export-memory
      -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false
      -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false
      -Wl,--wrap=__wasi_fd_close "$repo_root/scripts/signal-locks.c"
      "$libdir/waffle-process.o" -lsetjmp)
    "${cc[@]}" "${guest[@]}" -o "$work/signal-locks.wasm"
    "${cc[@]}" "${guest[@]}" -I "$repo_root/libc-bottom-half/headers/private" \
      -Wl,--wrap=__wasi_fd_fdstat_get,--wrap=__imported_wasi_snapshot_preview1_path_open \
      -Wl,--wrap=__imported_wasi_snapshot_preview1_fd_close \
      "$repo_root/scripts/signal-lock-host.c" -o "$work/signal-locks-host.wasm"
    if [[ -n ${WASMTIME_THREADS:-} ]]; then
      local who
      for who in main worker; do
        timeout 60 "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y,exceptions=y \
          "$work/signal-locks-host.wasm" "$who" > "$work/signal-locks.out"
        diff -u <(echo 'signal locks ok') "$work/signal-locks.out"
      done
    fi
  fi
  "${cc[@]}" "${flags[@]}" -I "$repo_root/libc-bottom-half/headers/private" \
    -I "$repo_root/libc-top-half/headers/private" \
    -Wl,--wrap=__waffle_runtime_signal,--wrap=__waffle_runtime_signal_mask \
    -Wl,--wrap=__waffle_runtime_claim_signal,--wrap=__waffle_runtime_fs_cwd_route \
    -Wl,--wrap=__waffle_runtime_fs_getcwd,--wrap=fstatat,--wrap=__waffle_signal_lock_enter,--wrap=__waffle_signal_lock_leave \
    -Wl,--wrap=__wasi_fd_prestat_get,--wrap=__wasi_fd_prestat_dir_name \
    -Wl,--wrap=__wasi_fd_fdstat_get,--wrap=__wasi_fd_close \
    -Wl,--wrap=__wasi_fd_renumber,--wrap=__waffle_rp_fd_dup \
    "$repo_root/scripts/signal-lock-order.c" "$libdir/waffle-process.o" \
    -o "$work/signal-lock-order.wasm"
  if [[ -n ${WASMTIME:-} ]]; then
    diff -u <(echo 'signal lock order ok') \
      <(timeout 60 "${engine[@]}" "$work/signal-lock-order.wasm")
  fi
}

check_signal_locks
