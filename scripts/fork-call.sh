# Sourced by smoke-test-sysroot.sh. __waffle_fork_call starts a child as a call in a copy of the
# memory, in programs with threads. Checks that
# - its member of libc.a has no wafflify.suspend, and a program that uses it imports fork_call and
#   exports wasi_thread_start even if it creates no thread;
# - a program with threads that doesn't use it links to the same bytes as without its members;
# - it behaves as its header says, against a host that copies the memory (scripts/fork-call-host.mts).
check_fork_call() {
  if [[ $target != *-threads ]]; then return; fi
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Wno-unused-parameter
            -Werror -pthread -Wl,--fatal-warnings,--import-memory,--export-memory,--max-memory=33554432)
  local program info gc

  "${cc[@]}" -x c - -o "$work/fork-call-alone.wasm" <<'C'
#include <wasi/waffle_fork_call.h>
static int child(void *argument) { return 0; }
int main(void) { return __waffle_fork_call(child, 0) < 0; }
C
  info=$(inspect_wasm "$work/fork-call-alone.wasm")
  for program in 'IMPORT=runtime_proc.fork_call:(i32)->(i32)' 'EXPORT=0:wasi_thread_start:(i32,i32)->()'; do
    if ! grep -Fxq "$program" <<< "$info"; then
      echo "FAIL: a program with only __waffle_fork_call has no $program" >&2
      exit 1
    fi
  done
  refuse_import '^IMPORT=(wafflify\.|runtime_proc\.fork_re)' "$work/fork-call-alone.wasm" \
    "__waffle_fork_call linked the fork that needs wafflify"

  cp "$libdir/libc.a" "$work/libc-without-fork-call.a"
  "$sdk/bin/llvm-ar" d "$work/libc-without-fork-call.a" waffle-fork-call.c.obj waffle-fork-state.c.obj
  if "$sdk/bin/llvm-nm" "$work/libc-without-fork-call.a" 2>/dev/null | grep ' T __waffle_fork_\(call\|begin\)$'; then
    echo "FAIL: the control archive still has __waffle_fork_call" >&2
    exit 1
  fi
  # Last, they can't change the order in which the linker first sees a name.
  if ! diff -u <(printf '%s\n' waffle-fork-call.c.obj waffle-fork-state.c.obj) \
      <("$sdk/bin/llvm-ar" t "$libdir/libc.a" | tail -n 2); then
    echo "FAIL: the members of __waffle_fork_call are not the last of libc.a" >&2
    exit 1
  fi
  # The new members define three hooks that others reach weakly: for signal handlers, longjmp and the
  # end of a thread. This program links all three callers.
  cat > "$work/hooks.c" <<'C'
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <syslog.h>
#include <time.h>
static sigjmp_buf back;
static pthread_key_t key;
static void leave(int sig) { siglongjmp(back, sig); }
static void *run(void *argument) {
  pthread_setspecific(key, argument);
  pthread_exit(argument);
}
int main(void) {
  pthread_t thread;
  signal(SIGUSR1, leave);
  if (!sigsetjmp(back, 1)) raise(SIGUSR1);
  if (pthread_key_create(&key, free) || pthread_atfork(0, 0, 0)) return 1;
  if (pthread_create(&thread, 0, run, malloc(1)) || pthread_join(thread, 0)) return 2;
  tzset();
  syslog(LOG_INFO, "%ld", random());
  return fflush(0);
}
C
  for program in "$work/hooks.c" "$repo_root/scripts/pthread-exit.c" "$repo_root/scripts/pthread-names.c"; do
    for gc in gc no-gc; do
      check_same_bytes "$program" "$gc"
    done
  done

  "${cc[@]}" "$repo_root/scripts/fork-call.c" -o "$work/fork-call.wasm" \
    -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false
  refuse_import '^IMPORT=wafflify\.' "$work/fork-call.wasm" "the fork-call guest imports wafflify"
  timeout 60 node "$repo_root/scripts/fork-call-host.mts" "$work/fork-call.wasm" > "$work/fork-call.out"
  diff -u <(printf 'child prints\nchild prints\nfork call ok\n') "$work/fork-call.out"
}

check_same_bytes() {
  local source=$1 gc=$2
  local program=${source##*/}
  local link=("${cc[@]}" -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false
    -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false "-Wl,--$gc-sections"
    "$source" "$libdir/waffle-process.o" -lsetjmp)
  # A program carries the name of its file.
  mkdir -p "$work/with" "$work/without"
  "${link[@]}" -o "$work/with/$program.wasm"
  "${link[@]}" -nodefaultlibs "$work/libc-without-fork-call.a" \
    "$("$clang" --target="$target" --print-libgcc-file-name)" -o "$work/without/$program.wasm"
  if ! cmp "$work/with/$program.wasm" "$work/without/$program.wasm"; then
    echo "FAIL: $program ($gc) changes with the members of __waffle_fork_call" >&2
    exit 1
  fi
}

check_fork_call
