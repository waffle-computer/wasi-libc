# Sourced by the threads sysroot smoke test. malloc's lock sleeps while another thread holds it.
# Without -fno-builtin the compiler drops an allocation that nobody reads.
"$clang" --target="$target" --sysroot="$sysroot" -pthread -O2 -Wall -Werror -fno-builtin \
  -D_WAFFLE_CONTINUATION_FORK -I "$repo_root/libc-bottom-half/headers/private" \
  -Wl,--wrap=sbrk,--wrap=__wasilibc_futex_wait \
  -Wl,--import-memory,--export-memory,--shared-memory,--max-memory=67108864,--fatal-warnings \
  "$repo_root/scripts/malloc-lock.c" "$libdir/waffle-continuation-fork.o" -o "$work/malloc-lock.wasm"
if [[ -n ${WASMTIME_THREADS:-} ]]; then
  for part in waiters parent child load; do
    diff -u <(echo 'malloc lock ok') <(timeout 60 "$WASMTIME_THREADS" run -S threads \
      -W threads=y,shared-memory=y,exceptions=y "$work/malloc-lock.wasm" "$part")
  done
fi
