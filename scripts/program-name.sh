# Sourced by smoke-test-sysroot.sh. Checks that
# - program-name.c has the same names, messages and exit codes as on Linux, for several argv[0];
# - it has empty names without arguments, and when the host can't give them: then main doesn't run;
# - a reactor has empty names and does not read the arguments;
# - only a program that uses a name links the code for it;
# - a program that doesn't, but has the whole of libc.a, runs also when the arguments can't be read;
# - main gets the names when only its own read of the arguments works.
check_program_name() {
  local src="$repo_root/scripts/program-name.c" dir="$work/program-name"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local native=(cc -O2) memory=() engine=() alone_engine=()
  if [[ -n ${WASMTIME:-} ]]; then
    engine=("$WASMTIME" run)
    alone_engine=("$WASMTIME" run)
  fi
  if [[ $target == *-threads ]]; then
    # The messages come from a second thread here.
    cc+=(-pthread)
    native+=(-pthread)
    memory=(-Wl,--import-memory,--export-memory)
    engine=()
    if [[ -n ${WASMTIME_THREADS:-} ]]; then
      engine=("$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y)
    fi
    if (( ${#alone_engine[@]} )); then alone_engine+=(-W threads=y,shared-memory=y); fi
  fi
  mkdir "$dir"
  check_unused_name
  check_late_malloc
  check_reactor_name
  check_command_name
}

check_unused_name() {
  "${cc[@]}" -x c - -o "$dir/dropped.wasm" <<'C'
#define _GNU_SOURCE
#include <err.h>
#include <errno.h>
void never_called(void) { warnx("%s", program_invocation_name); }
int main(void) { return 0; }
C
  refuse_import '^IMPORT=wasi_snapshot_preview1\.args_' "$dir/dropped.wasm" \
    "a call that the linker drops reads the arguments"
  "${cc[@]}" -x c - -o "$dir/arguments.wasm" <<'C'
int main(int argc, char **argv) { return !argv[0]; }
C
  refuse_import '^FUNC=__wasilibc_init_progname:' "$dir/arguments.wasm" \
    "a program that only reads argv sets the names"
  check_failed_read
}

# --whole-archive links the names into every program. A main without arguments then runs even if
# they can't be read, because the memory is too small or the host fails. One with arguments exits.
check_failed_read() {
  local small=(-Wl,--max-memory=262144)
  local fails=(-Wl,--wrap=__wasi_args_sizes_get)
  local whole=(-Wl,--whole-archive "$libdir/libc.a" -Wl,--no-whole-archive)
  cat > "$dir/void.c" <<'C'
#include <errno.h>
#include <stdio.h>
#include <wasi/api.h>
__wasi_errno_t __wrap___wasi_args_sizes_get(__wasi_size_t *count, __wasi_size_t *bytes) {
  return __WASI_ERRNO_IO;
}
int main(void) { printf("reached main, errno %d\n", errno); }
C
  sed 's/main(void)/main(int argc, char **argv)/' "$dir/void.c" > "$dir/argv.c"
  "${cc[@]}" "$dir/void.c" "${whole[@]}" "${small[@]}" -o "$dir/void-small.wasm"
  "${cc[@]}" "$dir/void.c" "${whole[@]}" "${fails[@]}" -o "$dir/void-fails.wasm"
  "${cc[@]}" "$dir/argv.c" "${whole[@]}" "${small[@]}" -o "$dir/argv-small.wasm"
  "${cc[@]}" "$dir/argv.c" "${whole[@]}" "${fails[@]}" -o "$dir/argv-fails.wasm"
  "${cc[@]}" "$dir/argv.c" "${small[@]}" -o "$dir/argv-alone-small.wasm"
  "${cc[@]}" "$dir/argv.c" "${fails[@]}" -o "$dir/argv-alone-fails.wasm"
  if (( ! ${#alone_engine[@]} )); then return; fi
  local large
  large=$(printf '%0100000d' 0)
  expect_run $'reached main, errno 0\nexit 0' "$dir/void-small.wasm" "$large" "$large" "$large"
  expect_run $'reached main, errno 0\nexit 0' "$dir/void-fails.wasm"
  expect_run 'exit 70' "$dir/argv-small.wasm" "$large" "$large" "$large"
  expect_run 'exit 71' "$dir/argv-fails.wasm"
  expect_run 'exit 70' "$dir/argv-alone-small.wasm" "$large" "$large" "$large"
  expect_run 'exit 71' "$dir/argv-alone-fails.wasm"
}

expect_run() { # TEXT WASM [ARGUMENT...]
  local want=$1
  shift
  record_run "$dir/wasm" "${alone_engine[@]}" -W unknown-imports-trap=y "$@"
  if ! diff -u <(echo "$want") "$dir/wasm"; then
    echo "FAIL: $1 when the arguments can't be read" >&2
    exit 1
  fi
}

# The program's malloc has no memory before its constructor ran, so the first read fails.
check_late_malloc() {
  "${cc[@]}" -x c - -o "$dir/late.wasm" <<'C'
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static char room[65536] __attribute__((aligned(16)));
static volatile size_t left;
void *malloc(size_t n) {
  n = (n + 15) & ~(size_t)15;
  if (n > left) { errno = ENOMEM; return NULL; }
  return room + (left -= n);
}
void free(void *p) { (void)p; }
void *calloc(size_t n, size_t m) { void *p = malloc(n * m); return p ? memset(p, 0, n * m) : p; }
void *realloc(void *p, size_t n) { void *q = malloc(n); return p && q ? memcpy(q, p, n) : q; }
__attribute__((constructor(101))) static void start(void) { left = sizeof room; }
int main(int argc, char **argv) {
  printf("%d [%s] [%s] [%s]\n", argc, argv[0], program_invocation_name, program_invocation_short_name);
  return 0;
}
C
  if (( ! ${#alone_engine[@]} )); then return; fi
  record_run "$dir/wasm" "${alone_engine[@]}" --argv0 /usr/bin/foo "$dir/late.wasm"
  diff -u <(printf '1 [/usr/bin/foo] [/usr/bin/foo] [foo]\nexit 0\n') "$dir/wasm"
}

check_reactor_name() {
  local reactor="$dir/reactor.wasm"
  "${cc[@]}" -mexec-model=reactor -x c - -o "$reactor" <<'C'
#define _GNU_SOURCE
#include <err.h>
#include <errno.h>
__attribute__((export_name("diagnose"))) void diagnose(void) {
  errno = ENOENT;
  warn("[%s] [%s]", program_invocation_name, program_invocation_short_name);
}
C
  refuse_import '^IMPORT=wasi_snapshot_preview1\.args_' "$reactor" "a reactor reads the arguments"
  if (( ! ${#alone_engine[@]} )); then return; fi
  timeout 60 "${alone_engine[@]}" --invoke diagnose "$reactor" > "$dir/out" 2> "$dir/err"
  test ! -s "$dir/out"
  diff -u <(echo ': [] []: No such file or directory') "$dir/err"
}

check_command_name() {
  local wrap=-Wl,--wrap=__wasi_args_sizes_get,--wrap=__wasi_args_get
  "${cc[@]}" "${memory[@]}" "$src" -o "$dir/names.wasm"
  "${cc[@]}" "${memory[@]}" "$wrap" -DFAKE_ARGS=__WASI_ERRNO_SUCCESS "$src" -o "$dir/none.wasm"
  "${cc[@]}" "${memory[@]}" "$wrap" -DFAKE_ARGS=__WASI_ERRNO_IO "$src" -o "$dir/failing.wasm"
  if (( ! ${#engine[@]} )); then return; fi

  "${native[@]}" "$src" -o "$dir/native"
  local name mode
  for name in names ./names /usr/bin/names /usr/bin/ / 'a b/c d' ''; do
    compare_with_linux "$name"
  done
  for mode in warn warnx err errx vwarn vwarnx verr verrx warn-null warnx-null err-null errx-null \
      warn-errno closed declarations; do
    compare_with_linux /usr/bin/names "$mode"
  done

  record_run "$dir/wasm" "${engine[@]}" "$dir/none.wasm"
  diff -u - "$dir/wasm" <<'TEXT'
constructor: [] []
main: [] []
one string: 1 1 1 1
exit 0
TEXT
  record_run "$dir/wasm" "${engine[@]}" "$dir/failing.wasm"
  diff -u - "$dir/wasm" <<'TEXT'
constructor: [] []
exit 71
TEXT
}

# Everything a program writes, and its exit code.
record_run() { # FILE COMMAND...
  local file=$1 status=0
  shift
  timeout 60 "$@" > "$file" 2> "$file.err" || status=$?
  cat "$file.err" >> "$file"
  echo "exit $status" >> "$file"
}

compare_with_linux() { # ARGV0 [MODE]
  local name=$1
  shift
  record_run "$dir/linux" bash -c 'exec -a "$0" "$@"' "$name" "$dir/native" "$@"
  record_run "$dir/wasm" "${engine[@]}" --argv0 "$name" "$dir/names.wasm" "$@"
  if ! diff -u "$dir/linux" "$dir/wasm"; then
    echo "FAIL: argv[0] '$name' $* differs from Linux" >&2
    exit 1
  fi
}

check_program_name
