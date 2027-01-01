# Sourced by smoke-test-sysroot.sh. ß has no upper case letter of its own, as in glibc. The one that Unicode
# has since 2008, ẞ, is a byte longer, and programs that change the case of a line in place lose letters with it.
# fnmatch and regexec still take the two for the same letter when case is ignored.
check_sharp_s() {
  local src="$repo_root/scripts/sharp-s.c" dir="$work/sharp-s"
  local engine=("${WASMTIME:-}" run)
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    engine+=(-W threads=y,shared-memory=y)
  fi
  mkdir "$dir"
  "${cc[@]}" "$src" -o "$dir/case.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi

  cc -O2 "$src" -o "$dir/native"
  timeout 60 "$dir/native" > "$dir/linux.txt"
  timeout 60 "${engine[@]}" "$dir/case.wasm" > "$dir/wasm.txt"
  diff -u "$dir/linux.txt" "$dir/wasm.txt"
}
check_sharp_s
