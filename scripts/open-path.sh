# Sourced by smoke-test-sysroot.sh. A path-only open (O_PATH, O_SEARCH or O_EXEC) reaches the
# Waffle hook with the O_PATH oflag and only O_DIRECTORY, O_NOFOLLOW and O_CLOEXEC kept. Without
# the profile it is a Preview 1 open without data rights. <sys/resource.h> declares the resource
# limit types and constants without the process-clock emulation, which getrusage still needs, and
# <dirent.h> leaves opendirat to the program.
check_open_path() {
  local compile=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror)
  local cc=("${compile[@]}" -Wl,--fatal-warnings)
  "${cc[@]}" "$repo_root/scripts/open-path.c" -o "$work/open-path.wasm"
  "${cc[@]}" "$repo_root/scripts/open-path-stock.c" -o "$work/open-path-stock.wasm"
  "${cc[@]}" "$repo_root/scripts/open-path-stock.c" "$libdir/waffle-process.o" \
    -o "$work/open-path-profile.wasm"
  if ! grep -Eq '^IMPORT=runtime_fs\.path_open_mode:' <<< "$(inspect_wasm "$work/open-path-profile.wasm")"; then
    echo "FAIL: a profile O_PATH open does not import runtime_fs.path_open_mode" >&2
    exit 1
  fi
  if [[ -n ${WASMTIME:-} ]]; then
    local engine=("$WASMTIME" run)
    if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
    mkdir -p "$work/open-path/dir"
    : > "$work/open-path/f"
    : > "$work/open-path/dir/g"
    diff -u <(echo 'open path ok') \
      <("${engine[@]}" --dir "$work/open-path::/w" "$work/open-path.wasm")
    diff -u <(echo 'open path stock ok') \
      <("${engine[@]}" --dir "$work/open-path::/w" "$work/open-path-stock.wasm")
  fi

  "${compile[@]}" -fsyntax-only -x c - <<'C'
#include <sys/resource.h>
_Static_assert(RLIM_INFINITY == ~0ULL, "RLIM_INFINITY");
_Static_assert(RLIM_SAVED_CUR == RLIM_INFINITY && RLIM_SAVED_MAX == RLIM_INFINITY, "RLIM_SAVED");
_Static_assert(sizeof(rlim_t) == sizeof(unsigned long long), "rlim_t");
_Static_assert(RLIMIT_NOFILE == 7 && RLIMIT_NLIMITS == 16 && RLIM_NLIMITS == RLIMIT_NLIMITS,
               "RLIMIT_*");
static const struct rlimit unlimited = {RLIM_INFINITY, RLIM_INFINITY};
int unlimited_cur(void) { return unlimited.rlim_cur == RLIM_INFINITY; }
C
  if "${compile[@]}" -fsyntax-only -x c - 2> "$work/getrusage-plain.err" <<'C'
#include <sys/resource.h>
int probe(void) { return getrusage(0, 0); }
C
  then
    echo "FAIL: <sys/resource.h> declares getrusage without _WASI_EMULATED_PROCESS_CLOCKS" >&2
    exit 1
  fi
  if ! grep -q "undeclared function 'getrusage'" "$work/getrusage-plain.err"; then
    cat "$work/getrusage-plain.err" >&2
    exit 1
  fi
  "${compile[@]}" -D_WASI_EMULATED_PROCESS_CLOCKS -fsyntax-only -x c - <<'C'
#include <sys/resource.h>
_Static_assert(RLIM_INFINITY == ~0ULL, "RLIM_INFINITY with the emulation");
int probe(struct rusage *usage) { return getrusage(RUSAGE_SELF, usage); }
C

  "${compile[@]}" -fsyntax-only -x c - <<'C'
#include <dirent.h>
#include <fcntl.h>
static DIR *opendirat(int dirfd, const char *name) {
  int fd = openat(dirfd, name, O_RDONLY | O_DIRECTORY);
  return fd < 0 ? 0 : fdopendir(fd);
}
DIR *probe(void) { return opendirat(AT_FDCWD, "."); }
C
}

check_open_path
