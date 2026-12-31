# Sourced by smoke-test-sysroot.sh. Checks that
# - dirent.c gives the same names as on Linux, and readdir's records can be copied as a struct dirent;
# - a host's name that is longer than d_name arrives whole.
check_dirent() {
  local src="$repo_root/scripts/dirent.c" dir="$work/dirent"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wno-unused-parameter -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then engine=("$WASMTIME" run --dir "$dir/wasm::/"); fi
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    if (( ${#engine[@]} )); then engine+=(-W threads=y,shared-memory=y); fi
  fi
  mkdir "$dir" "$dir/wasm" "$dir/linux"
  "${cc[@]}" "$src" -o "$dir/names.wasm"
  "${cc[@]}" -DFAKE_HOST -Wl,--wrap=__wasi_fd_readdir "$src" -o "$dir/long.wasm"
  if (( ! ${#engine[@]} )); then return; fi

  timeout 60 "${engine[@]}" "$dir/long.wasm" > "$dir/long.txt" || { cat "$dir/long.txt" >&2; exit 1; }
  test "$(grep -c ': 1 times a name of ' "$dir/long.txt")" -eq 21
  cc -O2 "$src" -o "$dir/native"
  (cd "$dir/linux" && timeout 60 ../native) > "$dir/linux.txt"
  timeout 60 "${engine[@]}" "$dir/names.wasm" > "$dir/wasm.txt" || { cat "$dir/wasm.txt" >&2; exit 1; }
  diff -u "$dir/linux.txt" "$dir/wasm.txt"
}
check_dirent
