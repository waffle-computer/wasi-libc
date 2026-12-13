# Sourced by smoke-test-sysroot.sh. Wrap boundaries in the final link so the
# tests exercise the archive's real hooks and the process object's translations.
routing_cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
  -I "$repo_root/libc-bottom-half/headers/private" -Wl,--max-memory=268435456)
routing_flags=()
if [[ "$target" == *-threads ]]; then
  routing_flags+=(-DWITH_BARRIERS -Wl,--wrap=__unlock)
fi
"${routing_cc[@]}" "${routing_flags[@]}" "$repo_root/scripts/cwd-route.c" \
  -Wl,--wrap=__waffle_runtime_fs_cwd_route,--wrap=__waffle_runtime_fs_getcwd \
  -Wl,--wrap=__waffle_runtime_fs_chdir,--wrap=__waffle_runtime_fs_fchdir \
  -Wl,--wrap=__waffle_runtime_fs_path_mkfifo,--wrap=fstatat,--wrap=realloc \
  -Wl,--wrap=__wasi_path_rename,--wrap=__wasi_path_link \
  "$libdir/waffle-process.o" -o "$work/cwd-route.wasm"
"${routing_cc[@]}" "$repo_root/scripts/preopen-scan.c" \
  -Wl,--wrap=__wasi_fd_prestat_get,--wrap=__wasi_fd_prestat_dir_name,--wrap=__wasi_fd_fdstat_get \
  -o "$work/preopen-scan.wasm"
"${routing_cc[@]}" "$repo_root/scripts/process-fallbacks.c" -Wl,--wrap=__wasi_poll_oneoff \
  -o "$work/stock-poll.wasm"
"${routing_cc[@]}" "$repo_root/scripts/process-fallbacks.c" -DWITH_PROFILE \
  -Wl,--wrap=__wasi_poll_oneoff,--wrap=__waffle_rp_clock_nanosleep \
  -Wl,--wrap=__waffle_rp_fd_dup,--wrap=__waffle_rp_fd_cloexec \
  "$libdir/waffle-process.o" -o "$work/process-fallbacks.wasm"

if [[ -n "${WASMTIME:-}" ]]; then
  routing_engine=("$WASMTIME" run -W unknown-imports-trap=y)
  if [[ "$target" == *-threads ]]; then
    routing_engine+=(-W threads=y,shared-memory=y)
  fi
  route_guest=("${routing_engine[@]}" "$work/cwd-route.wasm")
  "${route_guest[@]}" kernel
  "${route_guest[@]}" preopens
  for operation in name single pair; do
    "${route_guest[@]}" "$operation"
    "${route_guest[@]}" "$operation" error
  done
  if [[ "$target" == *-threads ]]; then
    "${route_guest[@]}" barriers
  fi
  if "${route_guest[@]}" invalid > "$work/invalid.out" 2>&1 ||
     ! grep -q 'unreachable' "$work/invalid.out"; then
    cat "$work/invalid.out" >&2
    echo "FAIL: invalid cwd route did not trap" >&2
    exit 1
  fi
  "${routing_engine[@]}" "$work/preopen-scan.wasm"
  readonly ex_oserr=71
  for fault in prestat fdstat; do
    status=0
    "${routing_engine[@]}" "$work/preopen-scan.wasm" "$fault" || status=$?
    if [[ $status != "$ex_oserr" ]]; then
      echo "FAIL: unexpected $fault result exited $status, expected EX_OSERR" >&2
      exit 1
    fi
  done
  "${routing_engine[@]}" "$work/stock-poll.wasm"
  "${routing_engine[@]}" "$work/process-fallbacks.wasm"
fi
