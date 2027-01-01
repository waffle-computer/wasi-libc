# Sourced by smoke-test-sysroot.sh. A stream writes as on Linux: at most 4,096 bytes at a time, unless
# one call brings more, so that a pipe never mixes them with the output of another program.
check_stdio_writes() {
  local src="$repo_root/scripts/stdio-writes.c" dir="$work/stdio-writes"
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then engine=("$WASMTIME" run --dir "$dir::/"); fi
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456 -Wl,--wrap=__writev_nocancel)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    if (( ${#engine[@]} )); then engine+=(-W threads=y,shared-memory=y); fi
  fi
  mkdir "$dir"
  "${cc[@]}" "$src" -o "$dir/writes.wasm"
  if (( ! ${#engine[@]} )); then return; fi

  cc -O2 "$src" -o "$dir/native"
  timeout 60 "$dir/native" > "$dir/linux.txt"
  timeout 60 "${engine[@]}" "$dir/writes.wasm" > "$dir/wasm.txt"
  diff -u "$dir/linux.txt" "$dir/wasm.txt"
}
check_stdio_writes
