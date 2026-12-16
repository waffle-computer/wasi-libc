# Sourced by smoke-test-sysroot.sh. Signals 32 to 34 are libc's on both targets. On the threads
# target pthread_kill, and raise on a secondary thread, reach runtime_proc.thread_kill only
# through waffle-process.o: libc.a alone imports nothing for them and fails with ENOSYS, and a
# profile link that never calls either retains no thread_kill import.
check_pthread_kill() {
  local src="$repo_root/scripts/pthread-kill.c" process="$libdir/waffle-process.o"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
            -Wl,--fatal-warnings)
  local engine=() info
  local thread_kill='IMPORT=runtime_proc.thread_kill:(i32,i32)->(i32)'
  if [[ $target == *-threads ]]; then
    cc+=(-pthread -Wl,--shared-memory,--import-memory,--export-memory,--max-memory=268435456)
    if [[ -n ${WASMTIME_THREADS:-} ]]; then
      engine=("$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y)
    fi
  elif [[ -n ${WASMTIME:-} ]]; then
    engine=("$WASMTIME" run -W unknown-imports-trap=y)
  fi

  "${cc[@]}" "$src" -o "$work/kill-stock.wasm"
  info=$(inspect_wasm "$work/kill-stock.wasm")
  if grep -Fq 'IMPORT=runtime_proc.thread_kill:' <<< "$info" ||
      { [[ $target == *-threads ]] && grep -q '^IMPORT=runtime_proc\.' <<< "$info"; }; then
    echo "FAIL: libc.a alone imported runtime_proc for pthread_kill:" >&2
    grep '^IMPORT=runtime_proc\.' <<< "$info" >&2
    exit 1
  fi
  if (( ${#engine[@]} )); then
    diff -u <(echo 'pthread_kill reserved ok') <(timeout 120 "${engine[@]}" "$work/kill-stock.wasm" reserved)
  fi

  if [[ $target != *-threads ]]; then
    if "${cc[@]}" -x c - -o "$work/kill-undeclared.wasm" 2> "$work/kill-undeclared.err" <<'C'
#include <signal.h>
int main(void) { return pthread_kill(0, 0); }
C
    then
      echo "FAIL: wasm32-wasip1 declares pthread_kill" >&2
      exit 1
    fi
    return
  fi

  if (( ${#engine[@]} )); then
    diff -u <(echo 'pthread_kill stock ok') <(timeout 120 "${engine[@]}" "$work/kill-stock.wasm" stock)
    "${cc[@]}" -DRECORD_HOOKS "$src" -o "$work/kill-hooks.wasm"
    diff -u <(echo 'pthread_kill hooks ok') <(timeout 120 "${engine[@]}" "$work/kill-hooks.wasm" hooks)
  fi

  "${cc[@]}" "$src" "$process" -o "$work/kill-profile.wasm"
  "${cc[@]}" -x c - -x none "$process" -o "$work/raise-profile.wasm" <<'C'
#include <signal.h>
int main(void) { return raise(SIGWINCH); }
C
  for info in kill-profile raise-profile; do
    if ! grep -Fxq "$thread_kill" <<< "$(inspect_wasm "$work/$info.wasm")"; then
      echo "FAIL: the $info link is missing $thread_kill" >&2
      exit 1
    fi
  done

  # Threads, signal masks and kill() alone keep no thread_kill import: a fork child's kill() to
  # itself raises on the main image without thread routing.
  "${cc[@]}" -x c - -x none "$process" -o "$work/kill-unused.wasm" <<'C'
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
static void *run(void *arg) { return arg; }
int main(void) {
  pthread_t thread;
  sigset_t set;
  sigemptyset(&set);
  if (pthread_sigmask(SIG_BLOCK, &set, 0) || kill(getpid(), 0)) return 1;
  if (pthread_create(&thread, 0, run, 0)) return 1;
  return pthread_join(thread, 0);
}
C
  if grep -Fq 'IMPORT=runtime_proc.thread_kill:' <<< "$(inspect_wasm "$work/kill-unused.wasm")"; then
    echo "FAIL: a program without pthread_kill or raise imported runtime_proc.thread_kill" >&2
    exit 1
  fi
}

check_pthread_kill
