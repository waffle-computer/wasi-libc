# Sourced by smoke-test-sysroot.sh for the threads target. A signal handler ends sem_wait and
# sem_timedwait with EINTR, following SA_RESTART as Linux does, also while main polls. With
# WASMTIME_THREADS set, the guests run.
check_sem_eintr() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -pthread
    "${musl_internal_includes[@]}" -I "$repo_root/libc-bottom-half/headers/private"
    -Wl,--fatal-warnings -Wl,--shared-memory,--import-memory,--export-memory
    -Wl,--max-memory=268435456)
  "${cc[@]}" -Wl,--wrap=__wasilibc_futex_wait_cp,--wrap=__wake \
    -Wl,--wrap=__waffle_runtime_claim_signal,--wrap=__waffle_runtime_signal \
    -Wl,--wrap=__waffle_runtime_signal_mask \
    "$repo_root/scripts/sem-eintr.c" -o "$work/sem-eintr.wasm"
  "${cc[@]}" -Wl,--wrap=clock_gettime "$repo_root/scripts/sem-eintr-busy.c" \
    -o "$work/sem-eintr-busy.wasm"
  if [[ -z ${WASMTIME_THREADS:-} ]]; then return; fi
  local engine=(timeout 120 "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y)
  diff -u <(echo 'sem eintr ok') <("${engine[@]}" "$work/sem-eintr.wasm")
  diff -u <(echo 'sem eintr busy ok') <("${engine[@]}" "$work/sem-eintr-busy.wasm")
}

check_sem_eintr
