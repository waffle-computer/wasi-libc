# Sourced by smoke-test-sysroot.sh. fflush moves a file back to where the program stopped reading. A
# pipe has no position, so its input stays in the stream, also for fflush(NULL); fclose and freopen
# drop it. unread-input.c prints the same on Linux. What ungetc pushed back goes. glibc does that only
# since 2.42, so those lines are fixed, and an older one isn't asked.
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
  for name in flush_one flush_all flush_wide seek reopen close_it files; do
    (cd "$dir/linux" && timeout 60 ../native "$name") < <(cat "$dir/lines") >> "$dir/linux.txt"
    timeout 60 "${engine[@]}" "$dir/unread.wasm" "$name" < <(cat "$dir/lines") >> "$dir/wasm.txt"
  done
  diff -u "$dir/linux.txt" "$dir/wasm.txt"

  cat > "$dir/pushed.txt" <<'LINES'
pushed
  read 0, push x, fflush: EINVAL
  fflush again: 0
  next: 0: ä€
  read 1, push xy, fflush: EINVAL
  fflush again: 0
  next: : ä€
  read 1, push 0y, fflush: EINVAL
  next: 0: ä€
  fflush(NULL): -1
  next: 0: ä€
  stdin, a pipe
  read 0, push x, fflush: 0
  next: 0: ä€
  read 1, push xy, fflush: 0
  next: : ä€
  read 1, push 2, fflush: 0
  next: 2: ä€
  memory
  read 0, push x, fflush: EINVAL
  next: one
  a cookie
  read 1, push xy, fflush: EINVAL
  next: ne
  read 0, push x, fflush: EINVAL
  write: 1 0
  next: newä€
  ungetwc, fflush: -1
  next: x
LINES
  timeout 60 "${engine[@]}" "$dir/unread.wasm" pushed < <(cat "$dir/lines") |
    diff -u "$dir/pushed.txt" -
  if printf '2.42\n%s\n' "$("$dir/native" version)" | sort -CV; then
    (cd "$dir/linux" && timeout 60 ../native pushed < <(cat "$dir/lines")) | diff -u "$dir/pushed.txt" -
  fi
}
check_unread_input
