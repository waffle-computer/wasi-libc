# Sourced by smoke-test-sysroot.sh for the threads target. A signal handler ends sem_wait and
# sem_timedwait with EINTR, following SA_RESTART as Linux does. With WASMTIME_THREADS set, the
# guest runs.
check_sem_eintr() {
  "$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -pthread \
    "${musl_internal_includes[@]}" -I "$repo_root/libc-bottom-half/headers/private" \
    -Wl,--fatal-warnings -Wl,--wrap=__wasilibc_futex_wait_cp,--wrap=__wake \
    -Wl,--shared-memory,--import-memory,--export-memory,--max-memory=268435456 \
    "$repo_root/scripts/sem-eintr.c" -o "$work/sem-eintr.wasm"
  if [[ -z ${WASMTIME_THREADS:-} ]]; then return; fi
  diff -u <(echo 'sem eintr ok') <(timeout 120 \
    "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y "$work/sem-eintr.wasm")
}

check_sem_eintr
