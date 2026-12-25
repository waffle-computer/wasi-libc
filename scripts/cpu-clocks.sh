# Sourced by smoke-test-sysroot.sh. Checks:
# - cpu-clocks.c, against a kernel that the program plays itself, with waffle-process.o and
#   without. The same program passes on Linux: cc -pthread scripts/cpu-clocks.c;
# - libc.a alone imports no Waffle function for these clocks;
# - the Open POSIX programs for these calls that neither read nor set a clock, as Wasmtime has none.
check_cpu_clocks() {
  local src="$repo_root/scripts/cpu-clocks.c" process="$libdir/waffle-process.o"
  local suite="$repo_root/test/open-posix-test-suite"
  local imported=__imported_wasi_snapshot_preview1
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local plays=("-Wl,--wrap=${imported}_clock_time_get" "-Wl,--wrap=${imported}_clock_res_get")
  local engine=() profile_engine=() memory=() program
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

  "${cc[@]}" "${memory[@]}" "${plays[@]}" "$src" -o "$work/cpu-clocks.wasm"
  refuse_import '^IMPORT=runtime_' "$work/cpu-clocks.wasm" \
    "libc.a alone imported a Waffle function for the CPU clocks"
  "${cc[@]}" "${plays[@]}" -DPROFILE -Wl,--wrap=__waffle_rp_process_id \
    -Wl,--wrap=__waffle_rp_getsid "$src" "$process" -o "$work/cpu-clocks-profile.wasm"
  if (( ${#engine[@]} )); then
    diff -u <(echo 'cpu clocks ok') <(timeout 120 "${engine[@]}" "$work/cpu-clocks.wasm")
  fi
  if (( ${#profile_engine[@]} )); then
    diff -u <(echo 'cpu clocks ok') <(timeout 120 "${profile_engine[@]}" "$work/cpu-clocks-profile.wasm")
  fi

  for program in 3-3 3-4 11-1; do
    "${cc[@]}" -std=gnu17 -w -I"$suite/include" \
      -c "$suite/conformance/definitions/time_h/$program.c" -o "$work/open-posix.o"
  done
  "${cc[@]}" "${memory[@]}" -std=gnu17 -w -D_WASI_EMULATED_GETPID -I"$suite/include" \
    "$suite/conformance/interfaces/pthread_condattr_setclock/1-3.c" -lwasi-emulated-getpid \
    -o "$work/open-posix.wasm"
  if (( ${#engine[@]} )); then
    timeout 120 "${engine[@]}" "$work/open-posix.wasm" > "$work/open-posix.out"
    grep -Fxq 'Test PASSED' "$work/open-posix.out"
  fi
}
check_cpu_clocks
