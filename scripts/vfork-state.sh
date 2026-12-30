# Sourced by smoke-test-sysroot.sh. A child of vfork has its parent's memory, and with it the parts
# of a process that libc keeps there: signal actions, the stack limits and the mark of a lock that
# holds signals back. Checks that
# - the parent has its own again, as the same program finds on Linux;
# - a program that calls vfork and sets no action or limit links neither.
# Threaded programs fork instead, so their child has a memory of its own.
check_vfork_state() {
  if [[ $target == *-threads ]]; then return; fi
  local src="$repo_root/scripts/vfork-state.c"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -D_WAFFLE_CONTINUATION_FORK -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local objects=("$libdir/waffle-process.o" "$libdir/waffle-continuation-fork.o")

  "${cc[@]}" "$src" "${objects[@]}" -o "$work/vfork-state.wasm"
  "${cc[@]}" -DFAKE_KERNEL -I "$repo_root/libc-bottom-half/headers/private" \
    -I "$repo_root/libc-top-half/headers/private" "$src" "${objects[@]}" \
    -o "$work/vfork-state-fake.wasm"
  if [[ -n ${WASMTIME:-} ]]; then
    cc -O2 "$src" -o "$work/vfork-state"
    "$work/vfork-state" > "$work/vfork-state.linux"
    test "$(wc -l < "$work/vfork-state.linux")" = 13
    # On its own, not inside the diff: a failed assertion after the last line shows only in the status.
    timeout 60 "$WASMTIME" run -W unknown-imports-trap=y "$work/vfork-state-fake.wasm" > "$work/vfork-state.out"
    diff -u "$work/vfork-state.linux" "$work/vfork-state.out"
  fi

  "${cc[@]}" -x c - -x none "${objects[@]}" -o "$work/vfork-alone.wasm" <<'C'
#include <unistd.h>
int main(void) {
  pid_t pid = vfork();
  if (pid == 0) _exit(0);
  return pid < 0;
}
C
  refuse_import '^FUNC=__(waffle_signal_(save|restore)_actions|sigaction):|^IMPORT=runtime_proc\.(claim_signal|prlimit):' \
    "$work/vfork-alone.wasm" "a program with vfork and no signal action linked the actions"
}
check_vfork_state
