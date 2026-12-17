# Sourced by smoke-test-sysroot.sh. On the threads target a secondary thread's exit reaches
# runtime_proc.thread_exit only through waffle-process.o: libc.a alone imports nothing for it, a
# threaded profile link imports it exactly once, and a profile link that never exits a secondary
# thread, or any link on wasm32-wasip1, retains no thread_exit import. Main's pthread_exit blocks
# its signals only in a program that links sigaction, so the stock links also cover that.
check_thread_exit() {
  local src="$repo_root/scripts/thread-exit.c" process="$libdir/waffle-process.o"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
            -Wl,--fatal-warnings)
  local thread_exit='IMPORT=runtime_proc.thread_exit:()->(i32)' info count

  if [[ $target != *-threads ]]; then
    "${cc[@]}" -x c - -x none "$process" -o "$work/exit-plain.wasm" <<'C'
#include <unistd.h>
int main(void) { return getpid() < 0; }
C
    if grep -Fq 'IMPORT=runtime_proc.thread_exit:' <<< "$(inspect_wasm "$work/exit-plain.wasm")"; then
      echo "FAIL: wasm32-wasip1 imported runtime_proc.thread_exit" >&2
      exit 1
    fi
    return
  fi
  cc+=(-pthread -Wl,--shared-memory,--import-memory,--export-memory,--max-memory=268435456)

  "${cc[@]}" "$src" -o "$work/exit-stock.wasm"
  if grep -q '^IMPORT=runtime_proc\.' <<< "$(inspect_wasm "$work/exit-stock.wasm")"; then
    echo "FAIL: libc.a alone imported runtime_proc for a thread's exit" >&2
    exit 1
  fi

  "${cc[@]}" "$src" "$process" -o "$work/exit-profile.wasm"
  info=$(inspect_wasm "$work/exit-profile.wasm")
  count=$(grep -c '^IMPORT=runtime_proc\.thread_exit:' <<< "$info" || true)
  if [[ $count != 1 ]] || ! grep -Fxq "$thread_exit" <<< "$info"; then
    echo "FAIL: the threaded profile link must import $thread_exit once, found $count" >&2
    grep '^IMPORT=runtime_proc\.' <<< "$info" >&2
    exit 1
  fi

  # A program that starts no thread never runs a secondary's exit.
  "${cc[@]}" -x c - -x none "$process" -o "$work/exit-unused.wasm" <<'C'
#include <unistd.h>
int main(void) { return getpid() < 0; }
C
  if grep -Fq 'IMPORT=runtime_proc.thread_exit:' <<< "$(inspect_wasm "$work/exit-unused.wasm")"; then
    echo "FAIL: a program without threads imported runtime_proc.thread_exit" >&2
    exit 1
  fi

  if [[ -n ${WASMTIME_THREADS:-} ]]; then
    "${cc[@]}" -DRECORD_HOOKS "$src" -o "$work/exit-hooks.wasm"
    local run=(timeout 120 "$WASMTIME_THREADS" run -S threads
               -W threads=y,shared-memory=y,exceptions=y "$work/exit-hooks.wasm")
    diff -u <(echo 'JDC21') <("${run[@]}")
    diff -u <(echo '00') <("${run[@]}" alone)
  fi
}

check_thread_exit
