# Sourced by smoke-test-sysroot.sh. acos, asin, atan and atan2 return the float, double or long
# double nearest to pi, pi/2, pi/4 and 3pi/4 where the exact result is one of them or too close
# to tell apart. With WASMTIME set, the guest runs.
check_inverse_trig() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  if [[ $target == *-threads ]]; then cc+=(-pthread); fi
  "${cc[@]}" "$repo_root/scripts/inverse-trig.c" -lc-printscan-long-double \
    -o "$work/inverse-trig.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi

  local engine=("$WASMTIME" run)
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  diff -u <(echo 'inverse trig ok') <("${engine[@]}" "$work/inverse-trig.wasm")
}

check_inverse_trig
