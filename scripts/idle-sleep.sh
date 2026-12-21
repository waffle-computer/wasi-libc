# Sourced by smoke-test-sysroot.sh. Checks:
# - waffle-idle-sleep.o imports exactly the four runtime_proc.sleep_* calls and
#   wafflify.suspend, and carries a weak 64 KiB 16-byte-aligned __waffle_fork_arena;
# - -D__WAFFLE_TEST_FORK_ARENA_BYTES=64 sizes __waffle_fork_arena identically in
#   both waffle-idle-sleep.c and waffle-continuation-fork.c;
# - stock links (with or without waffle-process.o) calling read, readv, fread,
#   poll and pselect import none of runtime_proc.sleep_* or wafflify.suspend;
# - linking waffle-idle-sleep.o alone or with waffle-continuation-fork.o (in either
#   order) shares one __waffle_fork_arena and keeps reserve-to-suspend strictly
#   inline (no intermediate call frame between sleep_reserve and wafflify.suspend);
# - wrapped runtime tests exercise sleep_read, sleep_ppoll (masked and unmasked),
#   stdio fread, fork landing (+1), errno preservation, trap on bad suspend return,
#   and threaded cancellation windows.
check_idle_sleep() {
  local sleep_object="$libdir/waffle-idle-sleep.o"
  local fork_object="$libdir/waffle-continuation-fork.o"
  local sleep_flags=()
  if [[ "$target" == *-threads ]]; then
    sleep_flags+=(-pthread)
  fi
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    "${sleep_flags[@]}" -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then
    engine=("$WASMTIME" run -W unknown-imports-trap=y)
    if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  fi

  # 1. Inspect waffle-idle-sleep.o directly.
  local sleep_obj_info sleep_runtime_imports expected_sleep_imports
  sleep_obj_info=$(inspect_wasm "$sleep_object")
  sleep_runtime_imports=$(printf '%s\n' "$sleep_obj_info" |
    grep -E '^IMPORT=(runtime_proc|wafflify)\.' | LC_ALL=C sort || true)
  expected_sleep_imports="IMPORT=runtime_proc.sleep_ppoll:(i32,i32,i32,i32,i32)->(i32)
IMPORT=runtime_proc.sleep_read:(i32,i32,i32,i32)->(i32)
IMPORT=runtime_proc.sleep_reserve:(i32,i32)->(i32)
IMPORT=runtime_proc.sleep_resume:()->(i32)
IMPORT=wafflify.suspend:(i32,i32)->(i32)"
  if [[ "$sleep_runtime_imports" != "$expected_sleep_imports" ]]; then
    echo "FAIL: waffle-idle-sleep.o runtime imports differ; got:" >&2
    printf '%s\n' "$sleep_runtime_imports" >&2
    exit 1
  fi
  if ! grep -qx 'SEGMENT=.bss.__waffle_fork_arena:16' <<< "$sleep_obj_info"; then
    echo "FAIL: waffle-idle-sleep.o has no 16-byte-aligned .bss.__waffle_fork_arena segment" >&2
    exit 1
  fi
  local sleep_syms
  sleep_syms=$("$sdk/bin/llvm-nm" --print-size "$sleep_object")
  if ! grep -Eq '^[0-9a-f]+ 00010000 [VvWw] __waffle_fork_arena$' <<< "$sleep_syms"; then
    echo "FAIL: waffle-idle-sleep.o __waffle_fork_arena is not weak 64 KiB:" >&2
    printf '%s\n' "$sleep_syms" >&2
    exit 1
  fi

  # 2. -D__WAFFLE_TEST_FORK_ARENA_BYTES=64 applies to waffle-idle-sleep.c too.
  "$clang" --target="$target" --sysroot="$sysroot" -O2 "${sleep_flags[@]}" \
    -I "$repo_root/libc-bottom-half/headers/private" \
    -D__WAFFLE_TEST_FORK_ARENA_BYTES=64 \
    -c "$repo_root/libc-bottom-half/sources/waffle-idle-sleep.c" -o "$work/sleep-arena-64.o"
  local arena64_syms
  arena64_syms=$("$sdk/bin/llvm-nm" --print-size "$work/sleep-arena-64.o")
  if ! grep -Eq '^[0-9a-f]+ 00000040 [VvWw] __waffle_fork_arena$' <<< "$arena64_syms"; then
    echo "FAIL: __WAFFLE_TEST_FORK_ARENA_BYTES=64 did not size waffle-idle-sleep.o arena" >&2
    exit 1
  fi

  # 3. Stock link (and process link) without waffle-idle-sleep.o: zero sleep/wafflify imports.
  cat > "$work/idle-sleep-probe.c" <<'EOF'
#define _GNU_SOURCE
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/select.h>
#include <sys/uio.h>
#include <unistd.h>
int main(void) {
  char buf[8];
  struct iovec iov = {buf, sizeof(buf)};
  struct pollfd pfd = {0, POLLIN, 0};
  fd_set rfds;
  FD_ZERO(&rfds);
  FD_SET(0, &rfds);
  sigset_t set;
  sigemptyset(&set);
  (void)read(0, buf, sizeof(buf));
  (void)readv(0, &iov, 1);
  (void)fread(buf, 1, sizeof(buf), stdin);
  (void)poll(&pfd, 1, 0);
  (void)pselect(1, &rfds, NULL, NULL, NULL, &set);
#ifdef WITH_FORK
  (void)fork();
#endif
  return 0;
}
EOF
  "${cc[@]}" "$work/idle-sleep-probe.c" -o "$work/idle-sleep-stock.wasm"
  refuse_import '^IMPORT=(runtime_proc\.sleep_|wafflify\.)' "$work/idle-sleep-stock.wasm" \
    "stock program imported sleep_* or wafflify.*"
  "${cc[@]}" "$work/idle-sleep-probe.c" "$libdir/waffle-process.o" \
    -o "$work/idle-sleep-process.wasm"
  refuse_import '^IMPORT=(runtime_proc\.sleep_|wafflify\.)' "$work/idle-sleep-process.wasm" \
    "process-only program imported sleep_* or wafflify.*"

  # 4. Verify linking waffle-idle-sleep.o standalone AND paired with
  #    waffle-continuation-fork.o in both link orders.
  "${cc[@]}" "$work/idle-sleep-probe.c" "$libdir/waffle-process.o" "$sleep_object" \
    -o "$work/idle-sleep-alone.wasm"
  local alone_info
  alone_info=$(inspect_wasm "$work/idle-sleep-alone.wasm")
  for spec in \
    "runtime_proc.sleep_read:(i32,i32,i32,i32)->(i32)" \
    "runtime_proc.sleep_ppoll:(i32,i32,i32,i32,i32)->(i32)" \
    "runtime_proc.sleep_reserve:(i32,i32)->(i32)" \
    "runtime_proc.sleep_resume:()->(i32)" \
    "wafflify.suspend:(i32,i32)->(i32)"; do
    if ! grep -qx "IMPORT=$spec" <<< "$alone_info"; then
      echo "FAIL: idle-sleep-alone.wasm missing $spec" >&2
      exit 1
    fi
  done

  local order
  for order in fork-first sleep-first; do
    local objs=("$fork_object" "$sleep_object")
    if [[ "$order" == sleep-first ]]; then
      objs=("$sleep_object" "$fork_object")
    fi
    "${cc[@]}" -D_WAFFLE_CONTINUATION_FORK -DWITH_FORK \
      "$work/idle-sleep-probe.c" "$libdir/waffle-process.o" "${objs[@]}" \
      -Wl,-Map,"$work/idle-sleep-$order.map" -o "$work/idle-sleep-$order.wasm"
    local arena_sections
    arena_sections=$(grep -cF '.bss.__waffle_fork_arena' "$work/idle-sleep-$order.map" || true)
    if [[ "$arena_sections" != 1 ]]; then
      echo "FAIL: $order link map has $arena_sections .bss.__waffle_fork_arena sections (expected 1)" >&2
      grep -F '__waffle_fork_arena' "$work/idle-sleep-$order.map" >&2 || true
      exit 1
    fi
    if ! grep -Fq 'waffle-continuation-fork.o:(.bss.__waffle_fork_arena)' "$work/idle-sleep-$order.map"; then
      echo "FAIL: $order link did not use waffle-continuation-fork.o's strong arena" >&2
      exit 1
    fi
  done

  # 5. Disassemble both hooks in the linked binary and prove zero intermediate
  #    call frame between sleep_reserve and wafflify.suspend (and immediately
  #    followed by sleep_resume).
  local paired_info hook
  paired_info=$(inspect_wasm "$work/idle-sleep-fork-first.wasm")
  local reserve_idx suspend_idx resume_idx
  reserve_idx=$(printf '%s\n' "$paired_info" | sed -n 's/^FUNC=__waffle_rp_sleep_reserve://p')
  suspend_idx=$(printf '%s\n' "$paired_info" | sed -n 's/^FUNC=__wafflify_suspend://p')
  resume_idx=$(printf '%s\n' "$paired_info" | sed -n 's/^FUNC=__waffle_rp_sleep_resume://p')
  if [[ -z "$reserve_idx" || -z "$suspend_idx" || -z "$resume_idx" ]]; then
    echo "FAIL: missing sleep_reserve/suspend/resume indices in paired wasm" >&2
    exit 1
  fi
  for hook in __waffle_sleep_read_hook __waffle_sleep_poll_hook; do
    local call_seq
    call_seq=$("$objdump" --disassemble-symbols="$hook" "$work/idle-sleep-fork-first.wasm" |
      awk -F'\t' '$2 == "call" { printf "%s ", ($3 + 0) }')
    if [[ "$call_seq" != *"$reserve_idx $suspend_idx $resume_idx "* ]]; then
      echo "FAIL: $hook call sequence [$call_seq] does not inline sleep_reserve($reserve_idx) -> wafflify.suspend($suspend_idx) -> sleep_resume($resume_idx)" >&2
      exit 1
    fi
  done

  # Verify fork, __waffle_sleep_read_hook, and __waffle_sleep_poll_hook all pass
  # the exact same single __waffle_fork_arena address to wafflify.suspend.
  local fork_arena read_arena poll_arena
  extract_suspend_arena() {
    "$objdump" --disassemble-symbols="$1" "$work/idle-sleep-fork-first.wasm" |
      awk -F'\t' -v target="$suspend_idx" '
        $2 == "i32.const" { prev2 = prev1; prev1 = $3; next }
        !found && $2 == "call" && ($3 + 0) == target { print prev2 "," prev1; found = 1 }
      '
  }
  fork_arena=$(extract_suspend_arena fork)
  read_arena=$(extract_suspend_arena __waffle_sleep_read_hook)
  poll_arena=$(extract_suspend_arena __waffle_sleep_poll_hook)
  if [[ -z "$fork_arena" || "$fork_arena" != "$read_arena" || "$fork_arena" != "$poll_arena" ]]; then
    echo "FAIL: arena mismatch across fork ($fork_arena), read ($read_arena), poll ($poll_arena)" >&2
    exit 1
  fi

  # 5b. On threads targets, link with real pthread_cancel retained and verify
  #     the compiled cancellation check stays adjacent to sleep_read and
  #     sleep_ppoll with zero loop instruction between them.
  if [[ "$target" == *-threads ]]; then
    cat > "$work/idle-sleep-cancel-probe.c" <<'EOF'
#define _GNU_SOURCE
#include <poll.h>
#include <pthread.h>
#include <unistd.h>
__attribute__((export_name("keep_cancel")))
int keep_cancel(pthread_t tid) { return pthread_cancel(tid); }
int main(void) {
  char buf[8];
  struct pollfd pfd = {0, POLLIN, 0};
  (void)read(0, buf, sizeof(buf));
  (void)poll(&pfd, 1, 0);
  return 0;
}
EOF
    "${cc[@]}" "$work/idle-sleep-cancel-probe.c" "$libdir/waffle-process.o" "$sleep_object" \
      -o "$work/idle-sleep-cancel.wasm"
    local cancel_info cancel_req_idx sleep_read_idx sleep_ppoll_idx
    cancel_info=$(inspect_wasm "$work/idle-sleep-cancel.wasm")
    cancel_req_idx=$(printf '%s\n' "$cancel_info" | sed -n 's/^FUNC=__waffle_cancel_requested://p')
    sleep_read_idx=$(printf '%s\n' "$cancel_info" | sed -n 's/^FUNC=__waffle_rp_sleep_read://p')
    sleep_ppoll_idx=$(printf '%s\n' "$cancel_info" | sed -n 's/^FUNC=__waffle_rp_sleep_ppoll://p')
    if [[ -z "$cancel_req_idx" || -z "$sleep_read_idx" || -z "$sleep_ppoll_idx" ]]; then
      echo "FAIL: missing cancel/sleep indices in threaded cancel probe" >&2
      exit 1
    fi
    local pair sym target_idx
    for pair in "waffle_sleep_read_once:$sleep_read_idx" "waffle_sleep_ppoll_once:$sleep_ppoll_idx"; do
      sym="${pair%%:*}"
      target_idx="${pair##*:}"
      if ! "$objdump" --disassemble-symbols="$sym" "$work/idle-sleep-cancel.wasm" |
          awk -F'\t' -v req="$cancel_req_idx" -v blk="$target_idx" '
            {
              op = $2
              gsub(/^[[:space:]]+|[[:space:]]+$/, "", op)
            }
            op == "call" && ($3 + 0) == req { seen_req = 1; next }
            seen_req && !seen_blk && op == "loop" { saw_loop = 1 }
            seen_req && op == "call" && ($3 + 0) == blk { seen_blk = 1 }
            END { exit !(seen_req && seen_blk && !saw_loop) }
          '; then
        echo "FAIL: $sym did not keep __waffle_cancel_requested adjacent to blocking import without loop" >&2
        "$objdump" --disassemble-symbols="$sym" "$work/idle-sleep-cancel.wasm" >&2
        exit 1
      fi
    done
  fi

  # 6. Wrapped runtime tests under WASMTIME (both without and with __waffle_fork_longjmp).
  local wraps=(
    -Wl,--wrap=__waffle_rp_sleep_read
    -Wl,--wrap=__waffle_rp_sleep_ppoll
    -Wl,--wrap=__waffle_rp_sleep_reserve
    -Wl,--wrap=__waffle_rp_sleep_resume
    -Wl,--wrap=__wafflify_suspend
  )
  "${cc[@]}" "${wraps[@]}" "$repo_root/scripts/idle-sleep.c" \
    "$libdir/waffle-process.o" "$sleep_object" -o "$work/idle-sleep-run.wasm"
  "${cc[@]}" -DWITH_FORK_LONGJMP -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false \
    -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false \
    "${wraps[@]}" "$repo_root/scripts/idle-sleep.c" \
    "$libdir/waffle-process.o" "$sleep_object" -lsetjmp -o "$work/idle-sleep-longjmp.wasm"

  if [[ -n ${WASMTIME:-} ]]; then
    diff -u <(echo 'idle sleep ok') <("${engine[@]}" "$work/idle-sleep-run.wasm")
    diff -u <(echo 'idle sleep ok') <("${engine[@]}" -W exceptions=y "$work/idle-sleep-longjmp.wasm")
    if "${engine[@]}" "$work/idle-sleep-run.wasm" trap > "$work/idle-sleep-trap.out" 2>&1 ||
        ! grep -q 'unreachable' "$work/idle-sleep-trap.out"; then
      cat "$work/idle-sleep-trap.out" >&2
      echo "FAIL: non-WAFFLIFY_RESUMED suspend return did not trap" >&2
      exit 1
    fi
  fi
}

check_idle_sleep
