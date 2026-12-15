#!/usr/bin/env bash
# Sourced in a subshell by smoke-test-sysroot.sh for both Preview 1 targets.
cc=("$clang" --target="$target" --sysroot="$sysroot" -Oz -Wall -Werror)

check_declaration() {
  local language=$1 expected=$2
  shift 2
  if "${cc[@]}" -x "$language" "$@" -fsyntax-only - 2>"$work/exit.err" <<'SRC'
#include <pthread.h>
void (*entry)(void *) = pthread_exit;
int no_return(void) { pthread_exit(0); }
SRC
  then
    [[ $expected == visible ]] && return
  elif [[ $expected == hidden ]] && grep -q "undeclared identifier 'pthread_exit'" "$work/exit.err"; then
    return
  fi
  echo "FAIL: expected $expected pthread_exit for $target $language $*" >&2
  cat "$work/exit.err" >&2
  exit 1
}

visibility=hidden
if [[ $target == *-threads ]]; then visibility=visible; fi
for language in c c++; do
  check_declaration "$language" "$visibility"
  check_declaration "$language" "$visibility" -pthread
  check_declaration "$language" "$visibility" -pthread -D_WASI_STRICT_PTHREAD
  check_declaration "$language" hidden -U_REENTRANT -D_WASI_STRICT_PTHREAD
done
if [[ $target != *-threads ]]; then return; fi

cc+=(-pthread "-Wl,--import-memory,--export-memory,--max-memory=33554432,--fatal-warnings")
"$sdk/bin/llvm-nm" -A "$libdir/libc.a" > "$work/libc.nm" 2>/dev/null
grep -Eq 'pthread_create.c.obj: .* W __wasi_thread_start_call$' "$work/libc.nm"
grep -Eq 'pthread_exit_unwind.s.obj: .* T __wasi_thread_start_call$' "$work/libc.nm"
grep -Eq 'pthread_exit_unwind.s.obj: .* d __pthread_exit_tag$' "$work/libc.nm"
if grep -E 'pthread_exit.*\.obj: .* U .*(__pthread_create|wasi_thread_start|__wasi_thread_spawn)' "$work/libc.nm"; then
  exit 1
fi

cat > "$work/create.c" <<'SRC'
#include <pthread.h>
static void *identity(void *p) { return p; }
int main(void) {
  pthread_t thread;
  void *result;
  return pthread_create(&thread, NULL, identity, &thread) ||
         pthread_join(thread, &result) || result != &thread;
}
SRC
cat > "$work/main-exit.c" <<'SRC'
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>
#ifdef WITH_CLEANUP
static void marker(void *p) { if (write(1, p, 1) != 1) _Exit(1); }
#endif
int main(void) {
#ifdef WITH_CLEANUP
  char local = 'C';
  pthread_cleanup_push(marker, &local);
#endif
  pthread_exit(0);
#ifdef WITH_CLEANUP
  pthread_cleanup_pop(0);
#endif
  return 2;
}
SRC

run_exit() {
  local exceptions=$1 expected=$2
  shift 2
  if [[ -z ${WASMTIME_THREADS:-} ]]; then return; fi
  timeout 60 "$WASMTIME_THREADS" run -S threads -W "threads=y,shared-memory=y,exceptions=$exceptions" \
    "$guest.wasm" "$@" >"$guest.out"
  diff -u <(printf %s "$expected") "$guest.out"
}

check_link() {
  local profile=$1 info
  shift
  guest="$work/$profile-$gc-$lto"
  echo "Checking pthread_exit $profile ($gc, $lto)"
  "${cc[@]}" "${flags[@]}" "-Wl,--why-extract=$guest.why,-Map=$guest.map" "$@" -o "$guest.wasm"
  info=$(inspect_wasm "$guest.wasm")
  grep -Fxq 'SHARED=env.memory' <<< "$info"
  if grep '^IMPORT=' <<< "$info" | grep -Ev '^IMPORT=(wasi_snapshot_preview1\.|env\.memory$|wasi\.thread-spawn:)'; then
    exit 1
  fi
  if grep -E 'EXPORT=4:|EXPORT=0:__waffle_signal_dispatch' <<< "$info" ||
     grep -E 'waffle-(signal|continuation-fork)\.' "$guest.why"; then
    exit 1
  fi
  "$objdump" -d --no-show-raw-insn "$guest.wasm" > "$guest.dis"
  awk '$1 ~ /^[0-9a-f]+:$/ {print $2}' "$guest.dis" > "$guest.ops"
  if grep -Ex 'try|catch|catch_all|delegate|rethrow|<unknown>' "$guest.ops"; then exit 1; fi
  grep -Fq 'libc.a(pthread_exit_core.c.obj)' "$guest.why"
  if [[ $profile != sjlj ]] && grep -F 'libsetjmp.a' "$guest.map" "$guest.why"; then exit 1; fi
  if [[ $profile == main* ]]; then
    if grep -E 'IMPORT=wasi.thread-spawn:|EXPORT=0:wasi_thread_start:' <<< "$info" ||
       grep -E '\((pthread_create.c|wasi_thread_start.s)\.obj\)' "$guest.why"; then exit 1; fi
  else
    grep -Fxq 'IMPORT=wasi.thread-spawn:(i32)->(i32)' <<< "$info"
    grep -Fxq 'EXPORT=0:wasi_thread_start:(i32,i32)->()' <<< "$info"
  fi
  if [[ $profile == create ]]; then
    grep -Fxq TAGS=0 <<< "$info"
    grep -Fq 'pthread_create.c.obj):(default_call)' "$guest.map"
    if grep -Ex 'try_table|throw|throw_ref' "$guest.ops" ||
       grep -E '\(pthread_(exit\.c|exit_unwind\.s|key_create\.c)\.obj\)' "$guest.why"; then exit 1; fi
    return
  fi
  grep -Fq 'pthread_exit.c.obj)' "$guest.why"
  grep -Eq 'pthread_exit_unwind.s.obj\)[[:space:]]+__pthread_exit_throw$' "$guest.why"
  if [[ $profile == main* ]]; then return; fi
  grep -Fq 'pthread_exit_unwind.s.obj):(__wasi_thread_start_call)' "$guest.map"
  grep -Fxq throw "$guest.ops"
  grep -Eq 'try_table[[:space:]]+\(catch [0-9]+ 0\)' "$guest.dis"
  if [[ $profile == sjlj ]]; then
    grep -Fxq TAGS=2 <<< "$info"
    grep -Fq libsetjmp.a "$guest.map"
    return
  fi
  grep -Fxq TAGS=1 <<< "$info"
}

check_matrix() {
  local gc=$1 lto=$2 guest
  local flags=("-Wl,--$gc-sections" "-f$lto")
  check_link create "$work/create.c"
  run_exit n ''
  check_link main "$work/main-exit.c"
  run_exit y ''
  check_link main-cleanup -DWITH_CLEANUP "$work/main-exit.c"
  run_exit y C
  check_link exit "$repo_root/scripts/pthread-exit.c"
  run_exit y IOJIOJPJ
  run_exit y CMDAB peers
  check_link sjlj -DUSE_SJLJ -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false \
    -Wl,-mllvm,-wasm-enable-sjlj,-mllvm,-wasm-use-legacy-eh=false "$repo_root/scripts/pthread-exit.c" -lsetjmp
  run_exit y LIOJLIOJPJ
  run_exit y CMDAB peers
}

for gc in gc no-gc; do
  check_matrix "$gc" no-lto
  check_matrix "$gc" lto
done

guest="$work/boundary"
"$clang" --target="$target" -mexception-handling -mllvm -wasm-use-legacy-eh=false \
  -c "$repo_root/scripts/pthread-exit-boundary.s" -o "$guest.o"
echo 'extern void check_boundary(void); int main(void) { check_boundary(); }' > "$guest.c"
"${cc[@]}" "$guest.c" "$guest.o" -o "$guest.wasm"
run_exit y ''

if [[ -n ${WASMTIME_THREADS:-} ]]; then
  rc=0
  timeout 60 "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y,exceptions=y \
    "$work/exit-gc-no-lto.wasm" recursive > "$work/recursive.out" 2> "$work/recursive.err" || rc=$?
  [[ $rc == 134 ]]
  grep -Eq 'wasm trap: .*unreachable.*instruction executed' "$work/recursive.err"
  diff -u <(printf P) "$work/recursive.out"
fi
