# Sourced by smoke-test-sysroot.sh. Only the additional threads archive opts in.
check_pthread_names() {
  local names="$libdir/libwaffle-pthread-names.a" process="$libdir/waffle-process.o"
  local src="$repo_root/scripts/pthread-names.c" out="$work/names.wasm"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
            -Wl,--max-memory=268435456)
  local object missing info spec
  if [[ "$target" == *-threads ]]; then
    cc+=(-pthread -Wl,--shared-memory -Wl,--import-memory)
  fi

  for object in stock process; do
    local link=()
    if [[ "$object" == process ]]; then link+=("$process"); fi
    if "${cc[@]}" -DSELF_ONLY "$src" "${link[@]}" -o "$out" 2>"$work/link-names.err"; then
      echo "FAIL: $object link unexpectedly provides pthread names" >&2
      exit 1
    fi
    missing=$(sed -n 's/^.*undefined symbol: //p' "$work/link-names.err" | LC_ALL=C sort -u)
    if [[ "$missing" != $'pthread_getname_np\npthread_setname_np' ]]; then
      cat "$work/link-names.err" >&2
      exit 1
    fi
  done

  if [[ "$target" != *-threads ]]; then
    test ! -e "$names"
    return
  fi

  # A program that never names a thread must not acquire a peer lookup or a
  # thread launcher just because the optional archive was present at link time.
  "${cc[@]}" "$work/gettid.c" "$process" -o "$out"
  cp "$out" "$work/without-names.wasm"
  "${cc[@]}" "$work/gettid.c" "$process" "$names" -o "$out"
  cmp "$work/without-names.wasm" "$out"
  info=$(inspect_wasm "$out")
  if grep -Eq '^(IMPORT=runtime_proc.thread_id_of:|IMPORT=wasi.thread-spawn:|EXPORT=0:wasi_thread_start:)' <<< "$info"; then
    echo "FAIL: unused pthread naming or startup code retained" >&2
    exit 1
  fi

  # Self-only callers still run in the supervised threads profile. Retain its
  # two entry points explicitly when the source has no pthread_create call.
  for object in self peer; do
    local profile=()
    if [[ "$object" == self ]]; then
      profile+=(-DSELF_ONLY -Wl,--export=__wasi_thread_spawn,--export=wasi_thread_start)
    fi
    "${cc[@]}" "${profile[@]}" "$src" "$libdir/waffle-command-cwd.o" "$process" "$names" -o "$out"
    info=$(inspect_wasm "$out")
    for spec in 'IMPORT=runtime_proc.thread_id:()->(i32)' \
                'IMPORT=runtime_proc.thread_id_of:(i32)->(i32)' \
                'IMPORT=wasi.thread-spawn:(i32)->(i32)' \
                'EXPORT=0:wasi_thread_start:(i32,i32)->()'; do
      if ! grep -Fxq "$spec" <<< "$info"; then
        echo "FAIL: $object naming guest is missing $spec" >&2
        exit 1
      fi
    done
  done
}
check_pthread_names
