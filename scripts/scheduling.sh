# Sourced by smoke-test-sysroot.sh. Checks:
# - scheduling.c's table for the pthread and sched_* scheduling calls, thread attributes and
#   pthread_create, and memalign. The same program passes on Linux for an unprivileged user:
#   cc -pthread scripts/scheduling.c;
# - libc.a alone imports nothing for any of them, and a profile link that uses only the pthread
#   and priority range calls gains no process import;
# - a program that defines memalign itself still links;
# - the Open POSIX programs for these calls that pass on Linux for an unprivileged user, except
#   those that fork, send signals or name process 1, and pthread_attr_setschedpolicy/4-1: musl
#   keeps an unknown policy in the attributes, and pthread_create refuses it.
check_scheduling() {
  local src="$repo_root/scripts/scheduling.c" process="$libdir/waffle-process.o"
  local suite="$repo_root/test/open-posix-test-suite"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=() programs=() info program
  if [[ $target == *-threads ]]; then
    cc+=(-pthread -Wl,--shared-memory,--import-memory,--export-memory)
    if [[ -n ${WASMTIME_THREADS:-} ]]; then
      engine=("$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y)
    fi
    programs=(
      interfaces/pthread_getschedparam/1-1
      interfaces/pthread_attr_setinheritsched/2-1
      interfaces/pthread_attr_setsched{param/1-1,param/1-2,policy/1-1}
      interfaces/pthread_attr_setscope/1-1
    )
  elif [[ -n ${WASMTIME:-} ]]; then
    engine=("$WASMTIME" run)
  fi

  "${cc[@]}" "$src" -o "$work/scheduling.wasm"
  refuse_import '^IMPORT=runtime_' "$work/scheduling.wasm" \
    "libc.a alone imported a Waffle function for scheduling"
  "${cc[@]}" -DNAMED_PROCESS "$src" -o "$work/scheduling-named.wasm"
  if (( ${#engine[@]} )); then
    for program in scheduling scheduling-named; do
      diff -u <(echo 'scheduling ok') <(timeout 120 "${engine[@]}" "$work/$program.wasm")
    done
  fi

  "${cc[@]}" -x c - -x none "$process" -o "$work/scheduling-profile.wasm" <<'C'
#include <pthread.h>
#include <sched.h>
int main(void) {
  int policy;
  struct sched_param param;
  if (pthread_getschedparam(pthread_self(), &policy, &param)) return 1;
  param.sched_priority = sched_get_priority_min(policy);
  return pthread_setschedparam(pthread_self(), policy, &param);
}
C
  info=$(inspect_wasm "$work/scheduling-profile.wasm")
  if grep -E '^IMPORT=runtime_proc\.(process_id|thread_id|getsid):' <<< "$info" >&2; then
    echo "FAIL: the pthread scheduling calls import a process lookup" >&2
    exit 1
  fi

  "${cc[@]}" -x c - -x none "$process" -o "$work/nice-profile.wasm" <<'C'
#include <sys/resource.h>
int main(int argc, char **argv) {
  return getpriority(PRIO_PROCESS, argc) || setpriority(PRIO_PROCESS, argc, 0);
}
C
  info=$(inspect_wasm "$work/nice-profile.wasm")
  local lookup
  for lookup in process_id thread_id getsid; do
    grep -Fq "IMPORT=runtime_proc.$lookup:" <<< "$info"
  done

  "${cc[@]}" -x c - -o "$work/own-memalign.wasm" <<'C'
#include <malloc.h>
#include <stdlib.h>
void *memalign(size_t alignment, size_t size) { return aligned_alloc(alignment, size); }
int main(void) {
  void *volatile p = malloc(1), *volatile q = memalign(64, 64);
  return !p || !q;
}
C

  programs+=(
    definitions/sched_h/{1-1,11-1,12-1,13-1,14-1,16-1,17-1,18-1,19-1,2-1,8-1,8-2,8-4}
    interfaces/sched_get_priority_{max,min}/{1-1,1-2,1-4,2-1}
    interfaces/sched_getparam/{1-1,2-1,3-1}
    interfaces/sched_getscheduler/{1-1,3-1,4-1}
    interfaces/sched_setscheduler/{17-1,19-1,19-5}
    interfaces/pthread_attr_getinheritsched/1-1
    interfaces/pthread_attr_getsched{param/1-1,policy/2-1}
    interfaces/pthread_attr_getscope/1-1
    interfaces/pthread_attr_setinheritsched/{1-1,4-1}
    interfaces/pthread_attr_setscope/4-1
  )
  for program in "${programs[@]}"; do
    if ! grep -q 'main *(' "$suite/conformance/$program.c"; then
      "${cc[@]}" -w -I"$suite/include" -c "$suite/conformance/$program.c" -o "$work/open-posix.o"
      continue
    fi
    # Some start functions are defined without their parameter, which a WebAssembly call traps on.
    "${cc[@]}" -std=gnu17 -w -D_WASI_EMULATED_GETPID -I"$suite/include" \
      "-Da_thread_func()=a_thread_func(void *unused)" \
      "-Dthread_func()=thread_func(void *unused)" \
      "$suite/conformance/$program.c" -lwasi-emulated-getpid -o "$work/open-posix.wasm"
    if (( ${#engine[@]} )) &&
        ! timeout 120 "${engine[@]}" "$work/open-posix.wasm" > "$work/open-posix.out" 2>&1; then
      cat "$work/open-posix.out" >&2
      echo "FAIL: Open POSIX $program" >&2
      exit 1
    fi
  done
}
check_scheduling
