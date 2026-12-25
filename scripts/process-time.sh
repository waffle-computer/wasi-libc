# Sourced by smoke-test-sysroot.sh. Checks:
# - process-time.c, against a host that the program plays itself, with waffle-process.o and
#   without;
# - only a program that asks for the time of its children imports runtime_proc.children_cpu_time.
check_process_time() {
  local src="$repo_root/scripts/process-time.c" process="$libdir/waffle-process.o"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
            -D_WASI_EMULATED_PROCESS_CLOCKS -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local clocks=(-lwasi-emulated-process-clocks)
  local plays=(-Wl,--wrap=__imported_wasi_snapshot_preview1_clock_time_get)
  local engine=() profile_engine=() memory=() info
  if [[ -n ${WASMTIME:-} ]]; then
    engine=("$WASMTIME" run)
    profile_engine=("$WASMTIME" run -W unknown-imports-trap=y)
  fi
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    memory=(-Wl,--import-memory,--export-memory)
    engine=()
    if [[ -n ${WASMTIME_THREADS:-} ]]; then
      engine=("$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y)
    fi
    # The engine for threads refuses imports that it doesn't know, so the program with the object
    # runs without it and starts none.
    if (( ${#profile_engine[@]} )); then profile_engine+=(-W threads=y,shared-memory=y); fi
  fi

  "${cc[@]}" "${memory[@]}" "${plays[@]}" "$src" "${clocks[@]}" -o "$work/process-time.wasm"
  refuse_import '^IMPORT=runtime_' "$work/process-time.wasm" \
    "libc.a alone imported a Waffle function for the time of a process"
  "${cc[@]}" "${plays[@]}" -DPROFILE -Wl,--wrap=__waffle_rp_children_cpu_time \
    "$src" "$process" "${clocks[@]}" -o "$work/process-time-profile.wasm"
  if (( ${#engine[@]} )); then
    diff -u <(echo 'process time ok') <(timeout 120 "${engine[@]}" "$work/process-time.wasm")
  fi
  if (( ${#profile_engine[@]} )); then
    diff -u <(echo 'process time ok') <(timeout 120 "${profile_engine[@]}" "$work/process-time-profile.wasm")
  fi

  "${cc[@]}" -x c - -x none "$process" "${clocks[@]}" -o "$work/clock-only.wasm" <<'C'
#include <time.h>
int main(void) { return clock() < 0; }
C
  refuse_import '^IMPORT=runtime_proc\.children_cpu_time:' "$work/clock-only.wasm" \
    "clock() alone asks for the time of children"
  "${cc[@]}" -x c - -x none "$process" "${clocks[@]}" -o "$work/children-time.wasm" <<'C'
#include <sys/times.h>
int main(void) { struct tms spent; return times(&spent) < 0; }
C
  info=$(inspect_wasm "$work/children-time.wasm")
  grep -Fxq 'IMPORT=runtime_proc.children_cpu_time:(i32)->(i32)' <<< "$info"
}
check_process_time
