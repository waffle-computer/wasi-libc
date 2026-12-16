#!/usr/bin/env bash
# Sourced by the threads sysroot smoke test. The test caller runs the
# secondary entry explicitly after a scripted spawn publishes its handle.
threaded_flags=(--target="$target" --sysroot="$sysroot" -pthread -Oz -Wall -Werror
  -Wl,--max-memory=268435456 -Wl,--wrap=__wasi_thread_spawn)
threaded_sources=("$repo_root/scripts/threaded-fork-return.c" "$repo_root/scripts/threaded-fork-enter.s")
"$clang" "${threaded_flags[@]}" "${threaded_sources[@]}" -o "$work/threaded-stock.wasm"
threaded_flags+=(-D_WAFFLE_CONTINUATION_FORK)
"$clang" "${threaded_flags[@]}" -I "$repo_root/libc-bottom-half/headers/private" \
  -Wl,--wrap=__waffle_runtime_fs_cwd_route,--wrap=__waffle_runtime_fs_getcwd,--wrap=__waffle_rp_thread_exit \
  -Wl,--wrap=__pthread_rwlock_rdlock "${threaded_sources[@]}" "$libdir/waffle-process.o" \
  "$continuation_object" -o "$work/threaded-return.wasm"
"$clang" "${threaded_flags[@]}" "$repo_root/scripts/threaded-fork-locks.c" \
  -Wl,--wrap=pthread_rwlock_rdlock,--wrap=pthread_rwlock_wrlock,--wrap=pthread_rwlock_unlock \
  -Wl,--wrap=__pthread_mutex_lock,--wrap=__ofl_lock,--wrap=__timedwait,--wrap=malloc,--wrap=free \
  "$continuation_object" -o "$work/threaded-locks.wasm"

# All internal locks active: ordering, reverse unwind, nonblocking ofl/syslog,
# zero copied waiters/wakes, preopens cold/populated/reset, cwd routes, need_locks.
"$clang" "${threaded_flags[@]}" "${musl_internal_includes[@]}" \
  "$repo_root/scripts/threaded-fork-order.c" "$repo_root/scripts/threaded-fork-enter.s" \
  -Wl,--wrap=__fork_lock,--wrap=__fork_unlock,--wrap=__fork_reset \
  -Wl,--wrap=__inhibit_ptc,--wrap=__release_ptc,--wrap=__reset_ptc \
  -Wl,--wrap=__trylock,--wrap=__lock,--wrap=__unlock,--wrap=__wake \
  -Wl,--wrap=__waffle_signal_atfork,--wrap=__pthread_key_atfork \
  -Wl,--wrap=__waffle_tl_atfork,--wrap=__malloc_atfork \
  -Wl,--wrap=malloc,--wrap=free \
  -Wl,--wrap=__wasi_fd_prestat_get \
  "$continuation_object" -lwasi-emulated-mman -o "$work/threaded-order.wasm"

# Pause a real sibling in localtime_r until fork reaches the timezone lock.
"$clang" --target="$target" --sysroot="$sysroot" -pthread -Oz -Wall -Werror \
  -D_WAFFLE_CONTINUATION_FORK -Wl,--wrap=__lock \
  -Wl,--import-memory,--export-memory,--shared-memory,--max-memory=33554432 \
  "$repo_root/scripts/threaded-fork-tz.c" "$continuation_object" -o "$work/threaded-tz.wasm"
if [[ -n "${WASMTIME_THREADS:-}" ]]; then
  timeout 60 "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y \
    --env TZ=UTC-5:30 "$work/threaded-tz.wasm"
fi

# Recursion guard and setjmp/longjmp/siglongjmp unwind (caught inside prepare + escaping).
"$clang" --target="$target" --sysroot="$sysroot" -pthread -Oz -Wall -Werror \
  -D_WAFFLE_CONTINUATION_FORK -I "$repo_root/libc-bottom-half/headers/private" \
  -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false \
  -Wl,--max-memory=268435456 -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false \
  "$repo_root/scripts/threaded-fork-guard.c" "$continuation_object" -lsetjmp \
  -o "$work/threaded-guard.wasm"

# Child repair from both main and secondary callers, deferred stack free, FILE/mutex safety,
# warm heap growth, and execve JSON/cwd allocation.
"$clang" "${threaded_flags[@]}" "${musl_internal_includes[@]}" \
  -Wl,--wrap=free,--wrap=__waffle_runtime_fs_cwd_route,--wrap=__waffle_runtime_fs_getcwd \
  -Wl,--wrap=__waffle_rp_thread_exit \
  "$repo_root/scripts/threaded-fork-repair.c" "$repo_root/scripts/threaded-fork-enter.s" \
  "$libdir/waffle-process.o" "$continuation_object" -o "$work/threaded-repair.wasm"

# Cold dlmalloc heap fork (zero prior allocations) on both parent and child branches.
"$clang" --target="$target" --sysroot="$sysroot" -pthread -Oz -Wall -Werror \
  -D_WAFFLE_CONTINUATION_FORK -Wl,--max-memory=268435456 \
  "$repo_root/scripts/threaded-fork-cold-heap.c" "$continuation_object" \
  -o "$work/threaded-cold-heap.wasm"

# Minimal link control: optional archives/members must NOT be pulled in when unused,
# while mandatory fork/ptc/allocator hooks remain present.
cat > "$work/threaded-min-link.c" <<'EOF'
#include <stdint.h>
#include <unistd.h>
int32_t __waffle_rp_signal(int32_t sig, int32_t mode) { (void)sig; (void)mode; return 0; }
int32_t __waffle_rp_fork_reserve(void) { return -11; }
int32_t __wafflify_suspend(int32_t arena, int32_t len) { (void)arena; (void)len; return 1; }
int32_t __waffle_rp_fork_resume(void) { return 0; }
int main(void) { return fork() == -1 ? 0 : 1; }
EOF
for mode in gc nogc; do
  gc_flag=(-Wl,--gc-sections)
  [[ "$mode" == nogc ]] && gc_flag=(-Wl,--no-gc-sections)
  "$clang" --target="$target" --sysroot="$sysroot" -pthread -Oz -Wall -Werror \
    -D_WAFFLE_CONTINUATION_FORK "${gc_flag[@]}" -Wl,--max-memory=268435456 \
    "$work/threaded-min-link.c" "$continuation_object" -lwasi-emulated-mman \
    -o "$work/threaded-min-$mode.wasm"
  min_info=$(inspect_wasm "$work/threaded-min-$mode.wasm")
  for forbidden in \
    FUNC=syslog: FUNC=openlog: FUNC=setlocale: FUNC=__newlocale: \
    FUNC=atexit: FUNC=__cxa_atexit: FUNC=at_quick_exit: \
    FUNC=random: FUNC=srandom: FUNC=__tzset: FUNC=__secs_to_zone: FUNC=getcwd: FUNC=chdir: \
    FUNC=__wasilibc_populate_preopens: FUNC=mmap: FUNC=munmap: \
    FUNC=__sigaction: FUNC=__waffle_signal_atfork: EXPORT=0:__waffle_signal_dispatch \
    FUNC=pthread_key_create: FUNC=__pthread_key_atfork: \
    FUNC=__ofl_lock: FUNC=__pthread_create: FUNC=__waffle_tl_atfork: \
    EXPORT=0:wasi_thread_start:; do
    if printf '%s\n' "$min_info" | grep -Fq "$forbidden"; then
      echo "FAIL: minimal threaded fork ($mode) unexpectedly retained $forbidden" >&2
      exit 1
    fi
  done
  if printf '%s\n' "$min_info" | grep -Fq 'IMPORT=wasi.thread-spawn:'; then
    echo "FAIL: minimal threaded fork ($mode) unexpectedly retained IMPORT=wasi.thread-spawn:" >&2
    exit 1
  fi
  for required in FUNC=__fork_lock: FUNC=__inhibit_ptc: FUNC=__malloc_atfork:; do
    if ! printf '%s\n' "$min_info" | grep -Fq "$required"; then
      echo "FAIL: minimal threaded fork ($mode) missing mandatory $required" >&2
      exit 1
    fi
  done
done

# Confirm threaded links with pthread_create resolve __waffle_tl_atfork strongly.
if ! inspect_wasm "$work/threaded-locks.wasm" | grep -Fq 'FUNC=__waffle_tl_atfork:'; then
  echo "FAIL: threaded-locks.wasm missing strong __waffle_tl_atfork from pthread_exit_core.c" >&2
  exit 1
fi

if [[ -n "${WASMTIME:-}" ]]; then
  run_threaded=(timeout 60 "$WASMTIME" run -W threads=y -W shared-memory=y -W exceptions=y)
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
  check_thread_return detached-exit TDTJAB 0 threaded-stock
  check_thread_return detached-exit TDTJAB
  check_thread_return detach-cleanup DTAB
  check_thread_return detach-after TDAB
  check_thread_return parent-exit PHTJAB
  check_thread_return refused-exit PHTJAB
  check_thread_return error-exit PHTJAB
  check_thread_return child-exit CR
  check_thread_return main-exit C
  check_thread_return exec-exit CER
  check_thread_return cleanup-fork HCR
  check_thread_return child-recursive HC
  check_thread_return tsd-fork HTCR
  check_thread_return prepare-exit QHPTJAB
  "${run_threaded[@]}" "$work/threaded-locks.wasm"
  mkdir -p "$work/order-root"
  "${run_threaded[@]}" --env TZ=UTC-5:30 --dir "$work/order-root::/" "$work/threaded-order.wasm"
  "${run_threaded[@]}" "$work/threaded-guard.wasm"
  check_thread_return main "" 0 threaded-repair
  check_thread_return secondary "" 0 threaded-repair
  "${run_threaded[@]}" "$work/threaded-cold-heap.wasm" parent
  "${run_threaded[@]}" "$work/threaded-cold-heap.wasm" child
  "${run_threaded[@]}" "$work/threaded-min-gc.wasm"
fi
