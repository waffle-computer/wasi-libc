# Sourced by smoke-test-sysroot.sh. What execvp tries, what it gives the shell, what it reports, and
# that it allocates nothing. See exec-path.c.
check_exec_path() {
  local out="$work/exec-path.txt" engine=() on_thread=()
  if [[ -n ${WASMTIME:-} ]]; then engine=("$WASMTIME" run -W unknown-imports-trap=y); fi
  if [[ $target == *-threads ]]; then
    if (( ${#engine[@]} )); then engine+=(-W threads=y,shared-memory=y); fi
    on_thread=(-pthread)
  fi
  # The engine that starts threads refuses imports that it doesn't know.
  if [[ $target == *-threads && -n ${WASMTIME_THREADS:-} ]]; then
    engine=("$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y)
    on_thread+=(-DON_THREAD -Wl,--import-memory,--export-memory
                -Wl,--wrap=__waffle_rp_thread_exit,--wrap=__waffle_runtime_signal)
  fi
  "$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${on_thread[@]}" \
    -I "$repo_root/libc-bottom-half/headers/private" -Wl,--wrap=__waffle_rp_exec,--wrap=malloc \
    -Wl,--max-memory=268435456 "$repo_root/scripts/exec-path.c" \
    "$libdir/waffle-process.o" -o "$work/exec-path.wasm"
  if (( ! ${#engine[@]} )); then return; fi
  timeout 60 "${engine[@]}" "$work/exec-path.wasm" > "$out" || { cat "$out" >&2; exit 1; }
  diff -u <(echo 'exec path ok') "$out"
}
check_exec_path
