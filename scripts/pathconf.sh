# Sourced by smoke-test-sysroot.sh. fpathconf and pathconf answer as on Linux.
check_pathconf() {
  local src="$repo_root/scripts/pathconf.c" dir="$work/pathconf"
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then engine=("$WASMTIME" run --dir "$dir/wasm::/"); fi
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    if (( ${#engine[@]} )); then engine+=(-W threads=y,shared-memory=y); fi
  fi
  mkdir "$dir" "$dir/wasm" "$dir/linux"
  "${cc[@]}" "$src" -o "$dir/pathconf.wasm"
  if (( ! ${#engine[@]} )); then return; fi

  cc -O2 "$src" -o "$dir/native"
  (cd "$dir/linux" && ../native) > "$dir/linux.txt"
  timeout 60 "${engine[@]}" "$dir/pathconf.wasm" > "$dir/wasm.txt" || { tail -1 "$dir/wasm.txt" >&2; exit 1; }
  diff -u "$dir/linux.txt" "$dir/wasm.txt"
}
check_pathconf
