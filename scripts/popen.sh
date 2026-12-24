# Sourced by smoke-test-sysroot.sh. Checks:
# - <stdio.h> declares popen and pclose, and libc.a defines them;
# - with waffle-process.o, popen spawns /bin/sh -c COMMAND with the child's end of a close-on-exec
#   pipe installed as its stdin or stdout, closes that end in the parent, clears close-on-exec on
#   its own end unless the mode has e, closes every other popen stream in the child, and cleans up
#   after a failed spawn; pclose closes the stream and returns the child's wait status, retrying
#   an interrupted wait. On wasm32-wasip1-threads neither acts on a pending cancel, as in musl,
#   while waitpid does. The guest wraps the kernel calls and the cancellation hooks, so with
#   WASMTIME set it runs against a stand-in kernel whose pipes are files in a scratch directory;
# - system starts /bin/sh -c COMMAND with the caller's mask and signals, ignores SIGINT and SIGQUIT
#   and holds SIGCHLD back meanwhile, puts them back, and returns the shell's wait status;
# - a stock link reaches posix_spawn and __waitpid_nocancel weakly and imports nothing from
#   runtime_proc: popen fails with ENOSYS before it creates anything, and pclose fails with ENOSYS
#   and leaves the stream open. system fails with ENOSYS before it touches a signal, and says that
#   there is no shell.
check_popen() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then
    engine=("$WASMTIME" run -W unknown-imports-trap=y)
    if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  fi

  local wraps=() call
  for call in __waffle_rp_pipe2 __waffle_rp_fd_cloexec __waffle_rp_spawn __waffle_rp_waitid; do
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

  wraps=()
  for call in __waffle_rp_spawn __waffle_rp_waitid sigaction sigprocmask; do
    wraps+=("-Wl,--wrap=$call")
  done
  "${cc[@]}" -I"$repo_root/libc-bottom-half/headers/private" "${wraps[@]}" \
    "$repo_root/scripts/system.c" "$libdir/waffle-process.o" -o "$work/system.wasm"
  if [[ -n ${WASMTIME:-} ]]; then
    if ! "${engine[@]}" "$work/system.wasm" > "$work/system.out"; then
      cat "$work/system.out" >&2
      echo "FAIL: the system guest failed" >&2
      exit 1
    fi
    diff -u <(echo 'system ok') "$work/system.out"
  fi

  "${cc[@]}" "$repo_root/scripts/popen-stock.c" -o "$work/popen-stock.wasm"
  refuse_import '^IMPORT=runtime_proc\.' "$work/popen-stock.wasm" \
    "a stock popen and pclose import runtime_proc"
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

  cat > "$work/shell-stock.c" <<'EOF'
#include <errno.h>
#include <stdlib.h>
int main(void) {
  if (system(NULL) != 0) return 1;
  errno = 0;
  return system("exit 0") != -1 || errno != ENOSYS;
}
EOF
  "${cc[@]}" "$work/shell-stock.c" -o "$work/shell-stock.wasm"
  if [[ -n ${WASMTIME:-} ]] && ! "${engine[@]}" "$work/shell-stock.wasm"; then
    echo "FAIL: a stock system does not fail with ENOSYS" >&2
    exit 1
  fi
}

check_popen
