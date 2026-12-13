# chdir owns the cwd buffers. A userspace chdir publishes its new cwd, and whether the cwd it
#     replaced was malloc'd, under the cwd lock, then frees only a buffer it replaced: never the
#     initial "/" literal, and never one twice. The guest wraps free and links either no Waffle hooks
#     or hooks whose chdir answers ENOSYS. It runs under a "/" preopen and a scoped one, where chdir
#     never asks the hook. With WASMTIME set, two directory changes run on one thread. On the threads
#     target a race build also wraps __unlock: a thread stops right after publishing its first chdir
#     while the main thread makes a whole one. It runs when WASMTIME_THREADS names a Wasmtime that
#     still runs wasi-threads guests (44 or older).
chdir_flags=(--target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -Wl,--gc-sections
  -Wl,--wrap=free)
for variant in stock hooks; do
  variant_flags=()
  [[ "$variant" == hooks ]] && variant_flags=(-DWITH_HOOKS)
  "$clang" "${chdir_flags[@]}" "${variant_flags[@]}" -Wl,--max-memory=268435456 \
    "$repo_root/scripts/chdir-ownership.c" -o "$work/chdir-$variant.wasm"
  if [[ "$target" == *-threads ]]; then
    "$clang" "${chdir_flags[@]}" "${variant_flags[@]}" -DWITH_RACE -pthread -Wl,--wrap=__unlock,--wrap=fstatat \
      -Wl,--import-memory,--export-memory,--shared-memory,--max-memory=1073741824 \
      "$repo_root/scripts/chdir-ownership.c" -o "$work/chdir-race-$variant.wasm"
  fi
done
if inspect_wasm "$work/chdir-stock.wasm" | grep -E '^IMPORT=runtime_'; then
  echo "FAIL: a stock chdir guest imported a Waffle function" >&2
  exit 1
fi
run_chdir_guest() {
  local engine=$1 guest=$2 layout=$3 phase=$4
  shift 4
  local mount=/
  [[ "$layout" == noroot ]] && mount=/sandbox
  if ! "$engine" run "$@" --dir "$work/chdir-root::$mount" "$work/$guest.wasm" "$layout" "$phase" \
    > "$work/$guest.out" 2>&1; then
    echo "FAIL: the $guest guest failed ($layout $phase):" >&2
    cat "$work/$guest.out" >&2
    exit 1
  fi
}
mkdir -p "$work/chdir-root/d/e"
: > "$work/chdir-root/file"
if [[ -n "${WASMTIME:-}" ]]; then
  chdir_wasmtime=()
  if [[ "$target" == *-threads ]]; then
    chdir_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  for variant in stock hooks; do
    for layout in root noroot; do
      run_chdir_guest "$WASMTIME" "chdir-$variant" "$layout" sequential "${chdir_wasmtime[@]}"
    done
  done
fi
if [[ "$target" == *-threads && -n "${WASMTIME_THREADS:-}" ]]; then
  for variant in stock hooks; do
    for layout in root noroot; do
      run_chdir_guest "$WASMTIME_THREADS" "chdir-race-$variant" "$layout" concurrent \
        -S threads -W threads=y,shared-memory=y
      run_chdir_guest "$WASMTIME_THREADS" "chdir-race-$variant" "$layout" lookup \
        -S threads -W threads=y,shared-memory=y
    done
  done
fi
