# Sourced by smoke-test-sysroot.sh. Record every call and both streams on glibc.
check_getopt() {
  local dir="$work/getopt"
  local sources=("$repo_root/scripts/getopt.c" "$repo_root/scripts/getopt-posix.c")
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=("${WASMTIME:-}" run)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    engine+=(-W threads=y,shared-memory=y)
  fi
  mkdir "$dir"
  "${cc[@]}" "${sources[@]}" -o "$dir/options.wasm"
  # A program can supply one entry point and use the others from libc.
  cat >"$dir/override.c" <<'C'
#include <getopt.h>
int getopt_long(int n, char *const *v, const char *s, const struct option *o, int *i)
{
	return getopt_long_only(n, v, s, o, i);
}
int main(void)
{
	char *args[] = {"test", "-ab", 0};
	if (getopt(2, args, "ab") != 'a') return 1;
	optreset = 1;
	return getopt_long(2, args, "ab", 0, 0) != 'a' || optreset;
}
C
  "${cc[@]}" "$dir/override.c" -o "$dir/override.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi
  timeout 60 "${engine[@]}" "$dir/override.wasm"

  cc -O2 "${sources[@]}" -o "$dir/native"
  LC_ALL=C timeout 60 "$dir/native" >"$dir/linux" 2>"$dir/linux.err"
  timeout 60 "${engine[@]}" "$dir/options.wasm" >"$dir/guest" 2>"$dir/guest.err" || {
    cat "$dir/guest.err" >&2
    exit 1
  }
  diff -u "$dir/linux" "$dir/guest"
  diff -u "$dir/linux.err" "$dir/guest.err"
}
check_getopt
