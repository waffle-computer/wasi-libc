# Sourced by smoke-test-sysroot.sh. Exercise local cwd publication with and
# without the profile, including resets during validation. Wasmtime 44 runs
# the real two-thread races at lookup and publication.
chdir_flags=(--target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -Wl,--gc-sections
  -I "$repo_root/libc-bottom-half/headers/private"
  -Wl,--wrap=strdup,--wrap=realloc,--wrap=strlen,--wrap=free,--wrap=fstatat,--wrap=__wasilibc_find_abspath_owned)
for variant in stock hooks; do
  variant_flags=()
  [[ "$variant" == hooks ]] && variant_flags=(-DWITH_HOOKS)
  "$clang" "${chdir_flags[@]}" "${variant_flags[@]}" -Wl,--max-memory=268435456 \
    "$repo_root/scripts/chdir-ownership.c" -o "$work/chdir-$variant.wasm"
  if [[ "$target" == *-threads ]]; then
    "$clang" "${chdir_flags[@]}" "${variant_flags[@]}" -DWITH_RACE -pthread -Wl,--wrap=__unlock \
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
  if ! timeout 120 "$engine" run "$@" --dir "$work/chdir-root::$mount" "$work/$guest.wasm" "$layout" "$phase" \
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
      run_chdir_guest "$WASMTIME_THREADS" "chdir-race-$variant" "$layout" reset \
        -S threads -W threads=y,shared-memory=y
      run_chdir_guest "$WASMTIME_THREADS" "chdir-race-$variant" "$layout" lookup \
        -S threads -W threads=y,shared-memory=y
    done
  done
fi
