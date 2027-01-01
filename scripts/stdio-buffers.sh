# Sourced by smoke-test-sysroot.sh. The streams of fopen, stdin and stdout hold as much as on Linux,
# and a program finds its file at the same place after each call in stdio-buffers.c.
check_stdio_buffers() {
  local src="$repo_root/scripts/stdio-buffers.c" dir="$work/stdio-buffers"
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then engine=("$WASMTIME" run --dir "$dir/wasm::/"); fi
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456
            -Wl,--wrap=__close_nocancel -Wl,--wrap=_Exit)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    if (( ${#engine[@]} )); then engine+=(-W threads=y,shared-memory=y); fi
  fi
  mkdir "$dir" "$dir/wasm" "$dir/linux"
  "${cc[@]}" "$src" -o "$dir/buffers.wasm"
  if (( ! ${#engine[@]} )); then return; fi

  cc -O2 "$src" -o "$dir/native"
  (cd "$dir/linux" && timeout 60 ../native < "$src") > "$dir/linux.txt"
  timeout 60 "${engine[@]}" "$dir/buffers.wasm" < "$src" > "$dir/wasm.txt"
  diff -u "$dir/linux.txt" "$dir/wasm.txt"
}
check_stdio_buffers
