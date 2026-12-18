# Sourced by smoke-test-sysroot.sh. setvbuf gives stderr a buffer when it has none and the caller
# passes none, and default stderr stays unbuffered. A program that never calls setvbuf links
# neither it nor malloc. With WASMTIME set, the guest runs every case in setvbuf.c.
check_setvbuf() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=("${WASMTIME:-}" run --dir "$work/setvbuf::.")
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    engine+=(-W threads=y,shared-memory=y)
  fi

  local use
  for use in plain 'setvbuf(stderr, NULL, _IOLBF, 0)'; do
    printf '#include <stdio.h>\nint main(void) { %s; return putc(65, stderr) != 65; }\n' \
      "${use/plain/}" > "$work/setvbuf-link.c"
    "${cc[@]}" "$work/setvbuf-link.c" -o "$work/setvbuf-link.wasm"
    refuse_import '^FUNC=(malloc|dlmalloc|aligned_alloc):' "$work/setvbuf-link.wasm" \
      "stderr with '$use' links malloc"
    if [[ $use != plain ]]; then continue; fi
    refuse_import '^FUNC=setvbuf:' "$work/setvbuf-link.wasm" "stderr alone links setvbuf"
  done

  "${cc[@]}" -Wl,--wrap=__writev_nocancel "$repo_root/scripts/setvbuf.c" -o "$work/setvbuf.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi
  mkdir "$work/setvbuf"
  local names name tail
  names=$("${engine[@]}" "$work/setvbuf.wasm")
  for name in $names; do
    diff -u <(echo "$name ok") <("${engine[@]}" "$work/setvbuf.wasm" "$name" 2> "$work/setvbuf.err")
    tail=
    if [[ $name == exit ]]; then tail=tail; fi
    diff -u <(printf %s "$tail") "$work/setvbuf.err"
  done
}

check_setvbuf
