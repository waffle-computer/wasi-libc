# Sourced by smoke-test-sysroot.sh. strftime and wcsftime give the same text as on Linux for every
# letter with every flag, a width and E or O.
check_strftime() {
  local src="$repo_root/scripts/strftime.c" dir="$work/strftime"
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then engine=("$WASMTIME" run); fi
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    if (( ${#engine[@]} )); then engine+=(-W threads=y,shared-memory=y); fi
  fi
  mkdir "$dir"
  "${cc[@]}" "$src" -o "$dir/letters.wasm"
  if (( ! ${#engine[@]} )); then return; fi

  cc -O2 "$src" -o "$dir/native"
  timeout 60 "$dir/native" > "$dir/linux.txt"
  timeout 60 "${engine[@]}" "$dir/letters.wasm" > "$dir/wasm.txt"
  cmp "$dir/linux.txt" "$dir/wasm.txt" || {
    diff --text "$dir/linux.txt" "$dir/wasm.txt" | head -20 >&2 || true
    exit 1
  }
}
check_strftime
