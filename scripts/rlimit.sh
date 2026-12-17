# Sourced by smoke-test-sysroot.sh. getrlimit, setrlimit and prlimit are in libc.a on both
# Preview 1 targets and reach runtime_proc.prlimit only through waffle-process.o:
# - libc.a alone imports nothing for them, and they fail with ENOSYS;
# - a profile link that calls them, or sysconf, imports runtime_proc.prlimit exactly once;
# - a profile link that calls neither imports no prlimit.
# With WASMTIME set, the stock guest and a guest that defines the hook itself run. The hook guest
# is also linked with a larger stack, which its RLIMIT_STACK must report.
check_rlimit() {
  local src="$repo_root/scripts/rlimit.c" process="$libdir/waffle-process.o"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local prlimit='IMPORT=runtime_proc.prlimit:(i32,i32,i32,i32)->(i32)' info count

  "${cc[@]}" "$src" -o "$work/rlimit-stock.wasm"
  if grep -q '^IMPORT=runtime_proc\.' <<< "$(inspect_wasm "$work/rlimit-stock.wasm")"; then
    echo "FAIL: libc.a alone imported runtime_proc for resource limits" >&2
    exit 1
  fi

  local caller
  for caller in 'struct rlimit l; return getrlimit(RLIMIT_NOFILE, &l);' \
                'return sysconf(_SC_OPEN_MAX) < 0;'; do
    "${cc[@]}" -x c - -x none "$process" -o "$work/rlimit-profile.wasm" <<C
#include <sys/resource.h>
#include <unistd.h>
int main(void) { $caller }
C
    info=$(inspect_wasm "$work/rlimit-profile.wasm")
    count=$(grep -c '^IMPORT=runtime_proc\.prlimit:' <<< "$info" || true)
    if [[ $count != 1 ]] || ! grep -Fxq "$prlimit" <<< "$info"; then
      echo "FAIL: '$caller' must import $prlimit once, found $count" >&2
      grep '^IMPORT=runtime_proc\.' <<< "$info" >&2
      exit 1
    fi
  done

  "${cc[@]}" -x c - -x none "$process" -o "$work/rlimit-unused.wasm" <<'C'
#include <unistd.h>
int main(void) { return getpid() < 0; }
C
  if grep -Fq 'IMPORT=runtime_proc.prlimit:' <<< "$(inspect_wasm "$work/rlimit-unused.wasm")"; then
    echo "FAIL: a program without limits or sysconf imported runtime_proc.prlimit" >&2
    exit 1
  fi

  if [[ -n ${WASMTIME:-} ]]; then
    local large_stack=8388608
    "${cc[@]}" -DFAKE_HOOK "$src" -o "$work/rlimit-hook.wasm"
    "${cc[@]}" -DFAKE_HOOK -DEXPECTED_STACK="$large_stack" -Wl,-z,stack-size="$large_stack" \
      "$src" -o "$work/rlimit-hook-large.wasm"
    local engine=("$WASMTIME" run) guest
    if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
    for guest in rlimit-stock rlimit-hook rlimit-hook-large; do
      diff -u <(echo 'rlimit ok') <("${engine[@]}" "$work/$guest.wasm")
    done
  fi
}

check_rlimit
