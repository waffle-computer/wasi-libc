# Sourced by smoke-test-sysroot.sh. Deferred cancellation exists only on the threads target, and
# only programs that call pthread_cancel pay for it: a plain threaded program links none of the
# hooks and keeps no dispatcher export, and wasm32-wasip1 libc.a has no cancellation code at all.
# pthread_cancel links the dispatcher export and SIGCANCEL's install, and reaches
# runtime_proc.thread_kill only through waffle-process.o.
# Rule 2 of wasi/waffle_cancel.h: between its entry test and the block, a window calls no function
# the sysroot defines, since an interrupt checkpoint at that function's entry could claim SIGCANCEL.
check_cancel_windows() {
  "$sdk/bin/llvm-nm" --defined-only --no-sort --format=just-symbols "$libdir/libc.a" \
    "$libdir"/waffle-*.o > "$work/cancel-defined"
  python3 - "$repo_root" "$work/cancel-defined" <<'PY'
import pathlib
import re
import sys

root = pathlib.Path(sys.argv[1])
defined = set(pathlib.Path(sys.argv[2]).read_text().split())


def arguments(text, start):
    depth = 1
    for end in range(start, len(text)):
        depth += {"(": 1, ")": -1}.get(text[end], 0)
        if depth == 0:
            return text[start:end]
    raise SystemExit("FAIL: a WAFFLE_CANCEL_WINDOW does not end")


windows = 0
wrong = []
for half in ("libc-bottom-half", "libc-top-half"):
    for source in (root / half).rglob("*.c"):
        text = source.read_text(errors="replace")
        for match in re.finditer(r"WAFFLE_CANCEL_WINDOW\(", text):
            windows += 1
            calls = re.findall(r"\b([A-Za-z_]\w*)\s*\(", arguments(text, match.end()))
            line = text.count("\n", 0, match.start()) + 1
            wrong += [f"{source.relative_to(root)}:{line}: {name}" for name in calls if name in defined]
if not windows or not defined:
    raise SystemExit("FAIL: found no cancellation windows or no defined functions to check")
if wrong:
    raise SystemExit("FAIL: a cancellation window calls a defined function:\n" + "\n".join(wrong))
PY
}

check_pthread_cancel() {
  local hooks='__waffle_cancel_(mark|requested|leave)' symbols
  if [[ $target != *-threads ]]; then
    symbols=$("$sdk/bin/llvm-nm" "$libdir/libc.a")
    if grep -Eq "$hooks" <<< "$symbols"; then
      echo "FAIL: wasm32-wasip1 libc.a references the cancellation hooks" >&2
      exit 1
    fi
    return
  fi

  check_cancel_windows
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -pthread
            "-Wl,--shared-memory,--import-memory,--export-memory,--max-memory=268435456,--fatal-warnings")
  local info

  # Every cancellation point and futex point, without pthread_cancel.
  "${cc[@]}" -x c - -o "$work/cancel-plain.wasm" <<'C'
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t c = PTHREAD_COND_INITIALIZER;
static void *run(void *arg) { return arg; }
int main(void) {
  char byte;
  struct pollfd fds = {0, POLLIN, 0};
  struct timespec now = {0, 0};
  sem_t sem;
  pthread_t thread;
  int fd = open("/dev/null", O_RDONLY);
  if (read(fd, &byte, 1) < 0 || write(1, "", 0) < 0 || poll(&fds, 1, 0) < 0) return 1;
  if (nanosleep(&now, 0) || close(fd) || sem_init(&sem, 0, 1) || sem_wait(&sem)) return 2;
  pthread_mutex_lock(&m);
  clock_gettime(CLOCK_REALTIME, &now);
  pthread_cond_timedwait(&c, &m, &now);
  pthread_mutex_unlock(&m);
  pthread_testcancel();
  printf("%d\n", fd);
  return pthread_create(&thread, 0, run, 0) || pthread_join(thread, 0);
}
C
  info=$(inspect_wasm "$work/cancel-plain.wasm")
  if grep -Eq "^FUNC=($hooks|pthread_cancel|__cancel):" <<< "$info" ||
      grep -Eq '^(IMPORT=runtime_proc\.|EXPORT=0:__waffle_signal_dispatch:)' <<< "$info"; then
    echo "FAIL: a program without pthread_cancel linked cancellation:" >&2
    grep -E "^FUNC=($hooks|pthread_cancel|__cancel):|^IMPORT=runtime_proc\.|__waffle_signal_dispatch" \
      <<< "$info" >&2
    exit 1
  fi

  "${cc[@]}" -x c - -o "$work/cancel-stock.wasm" <<'C'
#include <pthread.h>
int main(void) { return pthread_cancel(pthread_self()); }
C
  info=$(inspect_wasm "$work/cancel-stock.wasm")
  if ! grep -Fxq 'EXPORT=0:__waffle_signal_dispatch:()->(i32)' <<< "$info" ||
      ! grep -Fxq 'IMPORT=runtime_proc.signal:(i32,i32)->(i32)' <<< "$info" ||
      grep -Fq 'IMPORT=runtime_proc.thread_kill:' <<< "$info"; then
    echo "FAIL: pthread_cancel must link the dispatcher export and no thread_kill:" >&2
    grep -E '^(IMPORT|EXPORT)=' <<< "$info" >&2
    exit 1
  fi
  "${cc[@]}" -x c - -x none "$libdir/waffle-process.o" -o "$work/cancel-profile.wasm" <<'C'
#include <pthread.h>
int main(void) { return pthread_cancel(pthread_self()); }
C
  info=$(inspect_wasm "$work/cancel-profile.wasm")
  if ! grep -Fxq 'IMPORT=runtime_proc.thread_kill:(i32,i32)->(i32)' <<< "$info"; then
    echo "FAIL: the profile link of pthread_cancel is missing runtime_proc.thread_kill" >&2
    exit 1
  fi

  "${cc[@]}" "$repo_root/scripts/pthread-cancel.c" -o "$work/cancel-host.wasm"
  # Without the thread_kill hook, as a link without waffle-process.o.
  "${cc[@]}" -DCANCEL_WITHOUT_THREAD_KILL "$repo_root/scripts/pthread-cancel.c" \
    -o "$work/cancel-unsent.wasm"
  if [[ -n ${WASMTIME_THREADS:-} ]]; then
    local run=(timeout 120 "$WASMTIME_THREADS" run -S threads
               -W threads=y,shared-memory=y,exceptions=y)
    rm -rf "$work/cancel-tmp"
    mkdir "$work/cancel-tmp"
    diff -u <(echo 'pthread_cancel ok') \
      <("${run[@]}" --dir "$work/cancel-tmp::/tmp" "$work/cancel-host.wasm" cancel)
    diff -u <(echo 'pthread_cancel unsent ok') <("${run[@]}" "$work/cancel-unsent.wasm" unsent)
  fi
}

check_pthread_cancel
