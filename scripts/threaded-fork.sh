#!/usr/bin/env bash
# Sourced by the threads sysroot smoke test. The test caller runs the
# secondary entry explicitly after a scripted spawn publishes its handle.
threaded_flags=(--target="$target" --sysroot="$sysroot" -pthread -Oz -Wall -Werror
  -Wl,--max-memory=268435456 -Wl,--wrap=__wasi_thread_spawn)
threaded_sources=("$repo_root/scripts/threaded-fork-return.c" "$repo_root/scripts/threaded-fork-enter.s")
"$clang" "${threaded_flags[@]}" "${threaded_sources[@]}" -o "$work/threaded-stock.wasm"
threaded_flags+=(-D_WAFFLE_CONTINUATION_FORK)
"$clang" "${threaded_flags[@]}" -I "$repo_root/libc-bottom-half/headers/private" \
  -Wl,--wrap=__waffle_runtime_fs_cwd_route,--wrap=__waffle_runtime_fs_getcwd \
  "${threaded_sources[@]}" "$libdir/waffle-process.o" \
  "$continuation_object" -o "$work/threaded-return.wasm"
"$clang" "${threaded_flags[@]}" "$repo_root/scripts/threaded-fork-locks.c" \
  -Wl,--wrap=pthread_rwlock_rdlock,--wrap=pthread_rwlock_wrlock,--wrap=pthread_rwlock_unlock \
  -Wl,--wrap=__pthread_mutex_lock,--wrap=__ofl_lock,--wrap=__timedwait,--wrap=malloc,--wrap=free \
  "$continuation_object" -o "$work/threaded-locks.wasm"

if [[ -n "${WASMTIME:-}" ]]; then
  run_threaded=(timeout 60 "$WASMTIME" run -W threads=y -W shared-memory=y)
  check_thread_return() {
    local scenario=$1 expected=$2 status=${3:-0} guest=${4:-threaded-return} rc=0
    "${run_threaded[@]}" "$work/$guest.wasm" "$scenario" > "$work/threaded-return.out" || rc=$?
    if [[ "$rc" != "$status" ]] || ! printf %s "$expected" | cmp -s - "$work/threaded-return.out"; then
      echo "FAIL: $scenario returned $rc with $(cat "$work/threaded-return.out"), expected $status with $expected" >&2
      exit 1
    fi
  }
  # TSD destructor, join, atexit, buffered stdout. P/C mark atfork
  # callbacks, E the exec attempt and R the point just before return.
  check_thread_return ordinary TJAB 0 threaded-stock
  check_thread_return detached TDTJAB 0 threaded-stock
  check_thread_return ordinary TJAB
  check_thread_return detached TDTJAB
  check_thread_return parent PTJAB
  check_thread_return refused PTJAB
  check_thread_return error PTJAB
  check_thread_return child CR
  check_thread_return exec CER
  check_thread_return explicit C 37
  "${run_threaded[@]}" "$work/threaded-locks.wasm"
fi
