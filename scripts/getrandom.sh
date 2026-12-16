# Sourced by smoke-test-sysroot.sh. Checks:
# - <sys/random.h> declares getrandom and Linux's GRND_* values in every language mode, strict
#   C99 included, as glibc and musl do, and still declares getentropy;
# - <stdlib.h> declares arc4random, arc4random_buf and arc4random_uniform under _GNU_SOURCE,
#   _BSD_SOURCE or the default feature set and hides them in strict C99, as glibc does;
# - getrandom accepts GRND_NONBLOCK, GRND_RANDOM and GRND_INSECURE, fails unknown flags and
#   GRND_RANDOM | GRND_INSECURE with EINVAL, returns 0 for an empty request without passing the
#   buffer to the host, fails a null buffer with EFAULT, and returns at most 33554431 bytes per
#   call. With WASMTIME set, the guest runs.
check_getrandom() {
  local compile=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror)
  local cc=("${compile[@]}" -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local mode
  for mode in -std=c99 -std=gnu11 -std=c++17; do
    local lang=c
    if [[ $mode == *++* ]]; then lang=c++; fi
    "${compile[@]}" "$mode" -fsyntax-only -x "$lang" - <<'C'
#include <sys/random.h>
_Static_assert(GRND_NONBLOCK == 1 && GRND_RANDOM == 2 && GRND_INSECURE == 4, "GRND_*");
static ssize_t (*const probe)(void *, size_t, unsigned) = getrandom;
static int (*const entropy)(void *, size_t) = getentropy;
int use(void) { return probe != 0 && entropy != 0; }
C
  done

  local modes=(-std=gnu11 "-std=c99 -D_GNU_SOURCE" "-std=c99 -D_BSD_SOURCE")
  for mode in "${modes[@]}"; do
    # shellcheck disable=SC2086 # each mode is a list of flags
    "${compile[@]}" $mode -fsyntax-only -x c - <<'C'
#include <stdlib.h>
static void (*const fill)(void *, size_t) = arc4random_buf;
static uint32_t (*const draw)(void) = arc4random;
static uint32_t (*const bound)(uint32_t) = arc4random_uniform;
int use(void) { return fill != 0 && draw != 0 && bound != 0; }
C
  done
  if "${compile[@]}" -std=c99 -fsyntax-only -x c - 2> "$work/arc4random.err" <<'C'
#include <stdlib.h>
void *probe = (void *)arc4random_buf;
C
  then
    echo "FAIL: <stdlib.h> declares arc4random_buf in strict C99" >&2
    exit 1
  fi
  if ! grep -q "undeclared identifier 'arc4random_buf'" "$work/arc4random.err"; then
    cat "$work/arc4random.err" >&2
    exit 1
  fi

  "${cc[@]}" "$repo_root/scripts/getrandom.c" -o "$work/getrandom.wasm"
  if [[ -n ${WASMTIME:-} ]]; then
    local engine=("$WASMTIME" run)
    if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
    if ! "${engine[@]}" "$work/getrandom.wasm" > "$work/getrandom.out"; then
      cat "$work/getrandom.out" >&2
      echo "FAIL: the getrandom guest failed" >&2
      exit 1
    fi
    diff -u <(echo 'getrandom ok') "$work/getrandom.out"
  fi
}

check_getrandom
