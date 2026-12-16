# Sourced by smoke-test-sysroot.sh. The default printf and scanf have no long double
# conversions. A program that uses one (%Lf, %Le, %Lg or %La in the printf family, %Lf in the
# scanf family) gets libc's diagnostic on stderr, written with write(2), and abort() before any
# output. Linked with -lc-printscan-long-double, it prints the values. With WASMTIME set, the
# guest runs every mode both ways.
check_long_double() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  if [[ $target == *-threads ]]; then cc+=(-pthread); fi
  "${cc[@]}" "$repo_root/scripts/long-double.c" -o "$work/long-double-default.wasm"
  "${cc[@]}" "$repo_root/scripts/long-double.c" -lc-printscan-long-double \
    -o "$work/long-double-full.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi

  local engine=("$WASMTIME" run)
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  local message='long double conversions (%L) need -lc-printscan-long-double in the link'
  local -A expected=(
    [printf]='printf [1.500000 1.500000e+00 1.5 0x1.8p+0]'
    [snprintf]='snprintf [1.500000e+00]'
    [swprintf]='swprintf [1.5]'
    [sscanf]='sscanf [2.5]'
    [swscanf]='swscanf [2.5]'
  )
  local mode
  for mode in printf snprintf swprintf sscanf swscanf; do
    diff -u <(echo "${expected[$mode]}") <("${engine[@]}" "$work/long-double-full.wasm" "$mode")
    if "${engine[@]}" "$work/long-double-default.wasm" "$mode" > "$work/long-double.out" \
      2> "$work/long-double.err"; then
      echo "FAIL: $mode with a long double conversion did not abort without the library" >&2
      exit 1
    fi
    if [[ -s "$work/long-double.out" ]] || [[ $(head -n 1 "$work/long-double.err") != "$message" ]]; then
      echo "FAIL: $mode without the library did not abort with the diagnostic first:" >&2
      cat "$work/long-double.out" "$work/long-double.err" >&2
      exit 1
    fi
  done
}

check_long_double
