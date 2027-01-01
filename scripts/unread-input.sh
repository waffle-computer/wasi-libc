# Sourced by smoke-test-sysroot.sh. fflush moves a file back to where the program stopped reading. A
# pipe has no position, so its input stays in the stream, also for fflush(NULL); fclose and freopen
# drop it. unread-input.c prints the same on Linux. What ungetc put before the start of a file goes. glibc
# does that only since 2.42, so those lines are fixed, and an older one isn't asked. It also drops
# characters that this library keeps, so those are fixed too.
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
  for name in flush_one flush_all flush_wide seek reopen close_it files unbuffered; do
    (cd "$dir/linux" && timeout 60 ../native "$name") < <(cat "$dir/lines") >> "$dir/linux.txt"
    timeout 60 "${engine[@]}" "$dir/unread.wasm" "$name" < <(cat "$dir/lines") >> "$dir/wasm.txt"
  done
  diff -u "$dir/linux.txt" "$dir/wasm.txt"

  cat > "$dir/dropped.txt" <<'LINES'
pushed
  read 0, push x, fflush: EINVAL
  fflush again: 0
  next: 0: ä€
  read 0, push xy, fflush: EINVAL
  next: 0: ä€
  fflush(NULL): -1
  next: 0: ä€
  memory
  read 0, push x, fflush: EINVAL
  next: one
  a cookie
  read 0, push x, fflush: EINVAL
  next: one
  write next
  read 0, push x, fflush: EINVAL
  next: newä€
  a character that was read stays
  read n, fflush: 0
  read 0, push n, fflush: 0
  next: newä€
old_buffer
  read 1, push a, fflush: EINVAL
  next: nothing
  read 1, push a, fflush: EINVAL
  next: nothing
LINES
  cat > "$dir/kept.txt" <<'LINES'
kept
  read 1, push xy, fflush: EINVAL
  next: yx: ä€
  ungetwc
  fflush: -1
  next: x
  stdin, a pipe
  read 0, push x, fflush: 0
  next: x0: ä€
  memory
  read 1, push ax, fflush: EINVAL
  next: xabc
  a cookie, which fails with another error the second time
  read 0, push x, fflush: EINVAL
  next: xabc
LINES
  for name in pushed old_buffer kept; do
    timeout 60 "${engine[@]}" "$dir/unread.wasm" "$name" < <(cat "$dir/lines") >> "$dir/fixed.txt"
  done
  cat "$dir/dropped.txt" "$dir/kept.txt" | diff -u - "$dir/fixed.txt"

  if ! printf '2.42\n%s\n' "$("$dir/native" version)" | sort -CV; then return; fi
  for name in pushed old_buffer; do
    (cd "$dir/linux" && timeout 60 ../native "$name") < <(cat "$dir/lines")
  done | diff -u "$dir/dropped.txt" -
}
check_unread_input
