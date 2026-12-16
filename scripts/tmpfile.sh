# Sourced by smoke-test-sysroot.sh. The guest uses tmpfile() under a real
# temporary directory, which must be empty again when it exits.
check_tmpfile() {
  "$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -Wl,--fatal-warnings \
    "$repo_root/scripts/tmpfile.c" -o "$work/tmpfile.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi
  local engine=("$WASMTIME" run)
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  mkdir "$work/tmpfile-dir"
  "${engine[@]}" --dir "$work/tmpfile-dir::/tmp" "$work/tmpfile.wasm" > "$work/tmpfile.out"
  diff -u <(echo 'tmpfile ok') "$work/tmpfile.out"
  if [[ -n $(ls -A "$work/tmpfile-dir") ]]; then
    echo "FAIL: tmpfile left files in the temporary directory" >&2
    exit 1
  fi
}

check_tmpfile
