# Sourced by smoke-test-sysroot.sh. iconv stops in front of a character that the target encoding doesn't have:
# -1, EILSEQ, and the same positions and output as on Linux, also when the output buffer ends there.
check_iconv_missing() {
  local src="$repo_root/scripts/iconv-missing.c" dir="$work/iconv-missing"
  local engine=("${WASMTIME:-}" run)
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    engine+=(-W threads=y,shared-memory=y)
  fi
  mkdir "$dir"
  "${cc[@]}" "$src" -o "$dir/pairs.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi

  cc -O2 "$src" -o "$dir/native"
  timeout 60 "$dir/native" > "$dir/linux.txt"
  timeout 60 "${engine[@]}" "$dir/pairs.wasm" > "$dir/wasm.txt"
  cmp "$dir/linux.txt" "$dir/wasm.txt" || {
    diff "$dir/linux.txt" "$dir/wasm.txt" | head -20 >&2 || true
    exit 1
  }
}
check_iconv_missing
