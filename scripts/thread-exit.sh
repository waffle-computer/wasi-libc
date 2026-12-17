# Sourced by smoke-test-sysroot.sh. On the threads target a secondary thread's exit reaches
# runtime_proc.thread_exit only through waffle-process.o: libc.a alone imports nothing for it, a
# threaded profile link imports it exactly once, and a profile link that never exits a secondary
# thread, or any link on wasm32-wasip1, retains no thread_exit import. Main's pthread_exit blocks
# its signals only in a program that links sigaction or pthread_sigmask, which import signal_mask
# already: no other threaded program gains that import.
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

  check_exit_mask_imports

  if [[ -n ${WASMTIME_THREADS:-} ]]; then
    "${cc[@]}" -DRECORD_HOOKS "$src" -o "$work/exit-hooks.wasm"
    local run=(timeout 120 "$WASMTIME_THREADS" run -S threads
               -W threads=y,shared-memory=y,exceptions=y "$work/exit-hooks.wasm")
    diff -u <(echo 'JDC21') <("${run[@]}")
    diff -u <(echo '00') <("${run[@]}" alone)
    run_exit_signals
  fi
}

# Threaded programs that use signals without sigaction or pthread_sigmask. Each also links
# pthread_exit's main path, because any thread can end with it. Uses check_thread_exit's locals.
check_exit_mask_imports() {
  local name body
  while IFS='|' read -r name body; do
    "${cc[@]}" -D_GNU_SOURCE -x c - -x none "$process" -o "$work/exit-mask-$name.wasm" <<C
#include <pthread.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <unistd.h>
static void *worker(void *arg) {
  static sigset_t set;
  (void)set;
  $body
  return arg;
}
int main(void) {
  pthread_t thread;
  if (pthread_create(&thread, 0, worker, 0)) return 1;
  pthread_exit(0);
}
C
    if grep -Fq 'IMPORT=runtime_proc.signal_mask:' \
      <<< "$(inspect_wasm "$work/exit-mask-$name.wasm")"; then
      echo "FAIL: a threaded $name program imported runtime_proc.signal_mask" >&2
      exit 1
    fi
  done <<'PROGRAMS'
raise|raise(SIGUSR1);
kill|kill(getpid(), SIGUSR1);
pthread_kill|pthread_kill(pthread_self(), SIGUSR1);
sigqueue|sigqueue(getpid(), SIGUSR1, (union sigval){0});
sigpending|sigpending(&set);
sigsuspend|sigsuspend(&set);
pause|pause();
sigwait|int signal; sigwait(&set, &signal);
sigtimedwait|sigtimedwait(&set, 0, 0);
signalfd|signalfd(-1, &set, 0);
epoll_pwait|struct epoll_event event; epoll_pwait(0, &event, 1, 0, &set);
PROGRAMS
}

# Run libc's own block against a stand-in host, with and without link-time optimization.
run_exit_signals() {
  local variant optimize expected
  for variant in SIGACTION SIGMASK SIGPROCMASK; do
    expected=11
    [[ $variant != SIGACTION ]] || expected=10
    for optimize in -fno-lto -flto; do
      "${cc[@]}" "$optimize" -Wl,--gc-sections "-DWITH_$variant" \
        -I"$repo_root/libc-bottom-half/headers/private" "$repo_root/scripts/exit-signals.c" \
        -o "$work/exit-signals.wasm"
      run[-1]="$work/exit-signals.wasm"
      diff -u <(echo "$expected") <("${run[@]}")
      diff -u <(echo '00') <("${run[@]}" alone)
    done
  done
}

check_thread_exit
