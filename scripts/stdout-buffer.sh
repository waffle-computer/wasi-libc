# Sourced by smoke-test-sysroot.sh. stdout is line buffered on a terminal only, and the library knows
# that before the first newline. So the first line to a file or a pipe waits like the others, and
# fflush or fclose reports that it can't be written. stdout-buffer.c prints the same on Linux.
check_stdout_buffer() {
  local src="$repo_root/scripts/stdout-buffer.c" dir="$work/stdout-buffer" name system
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then engine=("$WASMTIME" run --dir "$dir/wasm::/"); fi
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    if (( ${#engine[@]} )); then engine+=(-W threads=y,shared-memory=y); fi
  fi
  mkdir "$dir" "$dir/wasm" "$dir/linux"
  "${cc[@]}" "$src" -o "$dir/buffer.wasm"
  if (( ! ${#engine[@]} )); then return; fi

  cc -O2 "$src" -o "$dir/native"
  local terminal=(python3 -c 'import os, pty, sys; sys.exit(os.waitstatus_to_exitcode(pty.spawn(sys.argv[1:])))')
  for system in linux wasm; do
    local run=("$dir/native")
    if [[ $system == wasm ]]; then run=("${engine[@]}" "$dir/buffer.wasm"); fi
    cd "$dir/$system"
    for name in printf puts putchar putc_unlocked fwrite wprintf putwchar line_buffered \
                fully_buffered unbuffered late_unbuffered late_own reopened \
                line_buffered_reopened used_reopened keeps_errno; do
      echo "$name, pipe"
      timeout 60 "${run[@]}" "$name" 2>&1 | cat
      echo "$name, file"
      timeout 60 "${run[@]}" "$name" > out 2>&1
      cat out
      echo "$name, terminal"
      timeout 60 "${terminal[@]}" "${run[@]}" "$name" < /dev/null
    done > "$dir/$system.txt"
    for name in results closes; do
      timeout 60 "${run[@]}" "$name" 2>&1 > /dev/full
    done >> "$dir/$system.txt"
    cd "$OLDPWD"
  done
  diff -u "$dir/linux.txt" "$dir/wasm.txt"
}
check_stdout_buffer
