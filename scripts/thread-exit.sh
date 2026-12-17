# Sourced by smoke-test-sysroot.sh. On the threads target a secondary thread's exit reaches
# runtime_proc.thread_exit only through waffle-process.o: libc.a alone imports nothing for it, a
# threaded profile link imports it exactly once, and a profile link that never exits a secondary
# thread, or any link on wasm32-wasip1, retains no thread_exit import. Main's pthread_exit blocks
# its signals, over signal_mask, only in a program that links a call which gives a signal a handler
# or a thread its own mask, even for one wait. No other threaded program gains that import.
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

# Link "$1", a worker's body, in a program whose main ends with pthread_exit, with the objects in
# the remaining arguments. Sets `imports` to the runtime_proc imports it retains. Uses
# check_thread_exit's locals.
link_exit_mask() {
  local body=$1
  shift
  cat > "$work/exit-mask.c" <<C
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/select.h>
#include <sys/signalfd.h>
#include <unistd.h>
static void *worker(void *arg) {
  static sigset_t set;
  static struct epoll_event event;
  static struct timeval zero;
  (void)set, (void)event, (void)zero;
  $body
  return arg;
}
int main(void) {
  pthread_t thread;
  if (pthread_create(&thread, 0, worker, 0)) return 1;
  pthread_exit(0);
}
C
  "${cc[@]}" -D_GNU_SOURCE "$work/exit-mask.c" "$@" -o "$work/exit-mask.wasm"
  imports=$(inspect_wasm "$work/exit-mask.wasm")
  imports=$(grep '^IMPORT=runtime_proc\.' <<< "$imports" || true)
}

# signal_mask is linked for main's exit by the waits under a temporary mask, and by no call that
# changes neither a mask nor a handler. A stock ppoll or pselect ignores its mask and imports
# nothing.
check_exit_mask_imports() {
  local name expected body found imports
  while IFS='|' read -r name expected body; do
    link_exit_mask "$body" "$process"
    found=none
    [[ $imports != *runtime_proc.signal_mask:* ]] || found=mask
    if [[ $found != "$expected" ]]; then
      echo "FAIL: a threaded $name program: expected $expected for signal_mask, found $found" >&2
      exit 1
    fi
  done <<'PROGRAMS'
raise|none|raise(SIGUSR1);
kill|none|kill(getpid(), SIGUSR1);
pthread_kill|none|pthread_kill(pthread_self(), SIGUSR1);
sigqueue|none|sigqueue(getpid(), SIGUSR1, (union sigval){0});
sigpending|none|sigpending(&set);
pause|none|pause();
sigwait|none|int signal; sigwait(&set, &signal);
sigtimedwait|none|sigtimedwait(&set, 0, 0);
signalfd|none|signalfd(-1, &set, 0);
poll|none|poll(0, 0, 0);
select|none|select(0, 0, 0, 0, &zero);
epoll_wait|none|epoll_wait(0, &event, 1, 0);
sigsuspend|mask|sigsuspend(&set);
epoll_pwait|mask|epoll_pwait(0, &event, 1, 0, &set);
epoll_pwait2|mask|epoll_pwait2(0, &event, 1, 0, &set);
ppoll|mask|ppoll(0, 0, 0, &set);
pselect|mask|pselect(0, 0, 0, 0, 0, &set);
PROGRAMS

  link_exit_mask 'ppoll(0, 0, 0, &set); pselect(0, 0, 0, 0, 0, &set);'
  if [[ -n $imports ]]; then
    echo "FAIL: a stock threaded ppoll and pselect program imported $imports" >&2
    exit 1
  fi
}

# Run libc's own block against a stand-in host, with and without link-time optimization.
run_exit_signals() {
  local variant optimize expected objects
  for variant in SIGACTION SIGMASK SIGPROCMASK SIGSUSPEND EPOLL_PWAIT EPOLL_PWAIT2 PPOLL PSELECT; do
    expected=11
    [[ $variant != SIGACTION ]] || expected=10
    objects=()
    [[ $variant != PPOLL && $variant != PSELECT ]] || objects=("$process")
    for optimize in -fno-lto -flto; do
      "${cc[@]}" "$optimize" -Wl,--gc-sections "-DWITH_$variant" \
        -I"$repo_root/libc-bottom-half/headers/private" "$repo_root/scripts/exit-signals.c" \
        ${objects[@]+"${objects[@]}"} -o "$work/exit-signals.wasm"
      run[-1]="$work/exit-signals.wasm"
      diff -u <(echo "$expected") <("${run[@]}")
      diff -u <(echo '00') <("${run[@]}" alone)
    done
  done
}

check_thread_exit
