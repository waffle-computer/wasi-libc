# Sourced by smoke-test-sysroot.sh. Every <threads.h> call links on both targets;
# thrd_exit is declared only where pthread_exit is. The threads target runs the
# conformance guest on real WASI threads.
check_c11_threads() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -std=c11 -O2 -Wall -Werror)
  local expected=hidden
  if [[ $target == *-threads ]]; then expected=visible; fi
  if "${cc[@]}" -x c -fsyntax-only - 2> "$work/thrd-exit.err" <<'C'
#include <threads.h>
void (*probe)(int) = thrd_exit;
C
  then
    [[ $expected == visible ]] || { echo "FAIL: $target declares thrd_exit" >&2; exit 1; }
  elif [[ $expected == visible ]] || ! grep -q "undeclared identifier 'thrd_exit'" "$work/thrd-exit.err"; then
    echo "FAIL: expected $expected thrd_exit on $target" >&2
    cat "$work/thrd-exit.err" >&2
    exit 1
  fi

  local single=()
  if [[ $target != *-threads ]]; then single=(-DSINGLE_THREADED); fi
  "${cc[@]}" "${single[@]}" -Wl,--fatal-warnings -x c - -o "$work/c11-single.wasm" <<'C'
#include <threads.h>
static once_flag once = ONCE_FLAG_INIT;
static int calls;
static void initialize(void) { calls++; }
static void destroy(void *value) { (void)value; }
#ifdef SINGLE_THREADED
static int entry(void *arg) { return arg != 0; }
#endif
int main(void) {
  mtx_t m;
  cnd_t c;
  tss_t key;
  int value;
  call_once(&once, initialize);
  call_once(&once, initialize);
  if (calls != 1) return 1;
  if (mtx_init(&m, mtx_timed) || mtx_lock(&m) || mtx_unlock(&m)) return 2;
  if (mtx_trylock(&m) || mtx_unlock(&m)) return 3;
  if (cnd_init(&c) || cnd_signal(&c) || cnd_broadcast(&c)) return 4;
  cnd_destroy(&c);
  mtx_destroy(&m);
  if (tss_create(&key, destroy) || tss_set(key, &value) || tss_get(key) != &value) return 5;
  tss_delete(key);
#ifdef SINGLE_THREADED
  thrd_t t;
  if (thrd_create(&t, entry, 0) != thrd_error) return 6;
#endif
  return 0;
}
C
  if [[ $target != *-threads ]]; then
    if [[ -n ${WASMTIME:-} ]]; then "$WASMTIME" run "$work/c11-single.wasm"; fi
    return
  fi

  "${cc[@]}" -pthread "-Wl,--import-memory,--export-memory,--max-memory=33554432,--fatal-warnings" \
    "$repo_root/scripts/c11-threads.c" -o "$work/c11-threads.wasm"
  if [[ -z ${WASMTIME_THREADS:-} ]]; then return; fi
  timeout 120 "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y,exceptions=y \
    "$work/c11-threads.wasm" > "$work/c11-threads.out"
  diff -u <(echo 'c11 threads ok') "$work/c11-threads.out"
}

check_c11_threads
