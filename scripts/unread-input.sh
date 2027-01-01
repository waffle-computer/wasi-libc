# Sourced by smoke-test-sysroot.sh. fflush moves a file back to where the program stopped reading. A
# pipe has no position, so its input stays in the stream, also for fflush(NULL); fclose and freopen
# drop it. Characters that ungetc put before a file's start have no position either, and fflush drops
# them. unread-input.c prints the same on Linux.
check_unread_input() {
  local src="$repo_root/scripts/unread-input.c" dir="$work/unread-input" name
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then engine=("$WASMTIME" run --dir "$dir/wasm::/"); fi
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    if (( ${#engine[@]} )); then engine+=(-W threads=y,shared-memory=y); fi
  fi
  mkdir "$dir" "$dir/wasm" "$dir/linux"
  "${cc[@]}" "$src" -o "$dir/unread.wasm"
  if (( ! ${#engine[@]} )); then return; fi

  cc -O2 "$src" -o "$dir/native"
  "$dir/native" > "$dir/lines"
  for name in flush_one flush_all flush_wide seek reopen close_it files pushed; do
    (cd "$dir/linux" && timeout 60 ../native "$name") < <(cat "$dir/lines") >> "$dir/linux.txt"
    timeout 60 "${engine[@]}" "$dir/unread.wasm" "$name" < <(cat "$dir/lines") >> "$dir/wasm.txt"
  done
  diff -u "$dir/linux.txt" "$dir/wasm.txt"
}
check_unread_input
