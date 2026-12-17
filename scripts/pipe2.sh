# Sourced by smoke-test-sysroot.sh. pipe2 accepts O_CLOEXEC and O_NONBLOCK, refuses every other flag
# before it creates a pipe, and closes both ends when one cannot be made nonblocking. With WASMTIME
# set the guest runs.
check_pipe2() {
  "$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -Wl,--fatal-warnings \
    -Wl,--max-memory=268435456 \
    -Wl,--wrap=__waffle_rp_pipe2,--wrap=__wasi_fd_fdstat_set_flags,--wrap=__close_nocancel \
    "$repo_root/scripts/pipe2.c" "$libdir/waffle-process.o" -o "$work/pipe2.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi
  local engine=("$WASMTIME" run -W unknown-imports-trap=y)
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  diff -u <(echo 'pipe2 ok') <("${engine[@]}" "$work/pipe2.wasm")
}

check_pipe2
