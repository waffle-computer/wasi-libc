# Sourced by smoke-test-sysroot.sh. CP932 has the characters of NEC and IBM and the private ones, and every text and
# character converts as on Linux.
check_iconv_cp932() {
  local src="$repo_root/scripts/iconv-cp932.c" dir="$work/iconv-cp932"
  local engine=("${WASMTIME:-}" run)
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    engine+=(-W threads=y,shared-memory=y)
  fi
  mkdir "$dir"
  "${cc[@]}" "$src" -o "$dir/all.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi

  cc -O2 "$src" -o "$dir/native"
  timeout 60 "$dir/native" > "$dir/linux.txt"
  timeout 60 "${engine[@]}" "$dir/all.wasm" > "$dir/wasm.txt"
  cmp "$dir/linux.txt" "$dir/wasm.txt" || {
    diff "$dir/linux.txt" "$dir/wasm.txt" | head -20 >&2 || true
    exit 1
  }
}
check_iconv_cp932
