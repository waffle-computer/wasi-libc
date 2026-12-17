# Sourced by smoke-test-sysroot.sh. Checks:
# - <stdio.h> declares popen and pclose, and libc.a defines them;
# - with waffle-process.o, popen spawns /bin/sh -c COMMAND with the child's end of a close-on-exec
#   pipe installed as its stdin or stdout, closes that end in the parent, clears close-on-exec on
#   its own end unless the mode has e, closes every other popen stream in the child, and cleans up
#   after a failed spawn; pclose closes the stream and returns the child's wait status, retrying
#   an interrupted wait. On wasm32-wasip1-threads neither acts on a pending cancel, as in musl,
#   while waitpid does. The guest wraps the kernel calls and the cancellation hooks, so with
#   WASMTIME set it runs against a stand-in kernel whose pipes are files in a scratch directory;
# - a stock link reaches posix_spawn and __waitpid_nocancel weakly and imports nothing from
#   runtime_proc: popen fails with ENOSYS before it creates anything, and pclose fails with ENOSYS
#   and leaves the stream open.
check_popen() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then
    engine=("$WASMTIME" run -W unknown-imports-trap=y)
    if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  fi

  local wraps=() call
  for call in __waffle_runtime_fs_cwd_route __waffle_runtime_fs_getcwd __waffle_rp_job_of \
    __waffle_rp_pipe2 __waffle_rp_fd_cloexec __waffle_rp_spawn __waffle_rp_start_status \
    __waffle_rp_release_start_status __waffle_rp_waitid; do
    wraps+=("-Wl,--wrap=$call")
  done
  "${cc[@]}" -I"$repo_root/libc-bottom-half/headers/private" "${wraps[@]}" \
    "$repo_root/scripts/popen.c" "$libdir/waffle-process.o" -o "$work/popen.wasm"
  if [[ -n ${WASMTIME:-} ]]; then
    mkdir "$work/popen-dir"
    if ! "${engine[@]}" --dir "$work/popen-dir::/work" "$work/popen.wasm" > "$work/popen.out"; then
      cat "$work/popen.out" >&2
      echo "FAIL: the popen guest failed" >&2
      exit 1
    fi
    diff -u <(echo 'popen ok') "$work/popen.out"
  fi

  "${cc[@]}" "$repo_root/scripts/popen-stock.c" -o "$work/popen-stock.wasm"
  if grep -E '^IMPORT=runtime_proc\.' <<< "$(inspect_wasm "$work/popen-stock.wasm")"; then
    echo "FAIL: a stock popen and pclose import runtime_proc" >&2
    exit 1
  fi
  if [[ -n ${WASMTIME:-} ]]; then
    mkdir "$work/popen-stock-dir"
    if ! "${engine[@]}" --dir "$work/popen-stock-dir::/work" "$work/popen-stock.wasm" \
      > "$work/popen-stock.out"; then
      cat "$work/popen-stock.out" >&2
      echo "FAIL: the stock popen guest failed" >&2
      exit 1
    fi
    diff -u <(echo 'popen stock ok') "$work/popen-stock.out"
  fi
}

check_popen
