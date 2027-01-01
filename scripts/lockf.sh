# Sourced by smoke-test-sysroot.sh. Checks that
# - lockf.c, with a table of locks behind waffle-locks.o, answers as the same program on Linux;
# - lockf links without waffle-process.o and waffle-locks.o, and fails with ENOTSUP then;
# - a program without lockf does not link it.
check_lockf() {
  local src="$repo_root/scripts/lockf.c" locks="$libdir/waffle-locks.o" dir="$work/lockf"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Wextra -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then engine=("$WASMTIME" run --dir "$dir::/"); fi
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    if (( ${#engine[@]} )); then engine+=(-W threads=y,shared-memory=y); fi
  fi
  mkdir "$dir"
  "${cc[@]}" -DFAKE_KERNEL -Wl,--wrap=__waffle_rf_fd_lock "$src" "$locks" -o "$dir/table.wasm"
  "${cc[@]}" -x c - -o "$dir/stock.wasm" <<'C'
// <fcntl.h> alone declares it too, as on Linux.
#include <errno.h>
#include <fcntl.h>
int main(void) {
  int fd = open("stock", O_RDWR | O_CREAT, 0644);
  for (int op = F_ULOCK; op <= F_TEST; op++)
    if (fd < 0 || lockf(fd, op, 0) != -1 || errno != ENOTSUP) return 1 + op;
  return 0;
}
C
  "${cc[@]}" -x c - -x none "$locks" -o "$dir/unused.wasm" <<'C'
#include <fcntl.h>
int main(void) { return fcntl(0, F_GETFL) < 0; }
C
  refuse_import '^FUNC=lockf:' "$dir/unused.wasm" "a program without lockf links it"
  if (( ! ${#engine[@]} )); then return; fi

  cc -O2 "$src" -o "$dir/native"
  (cd "$dir" && timeout 60 ./native library > linux.txt)
  test "$(wc -l < "$dir/linux.txt")" -ge 40
  timeout 60 "${engine[@]}" "$dir/table.wasm" library > "$dir/table.txt"
  diff -u "$dir/linux.txt" "$dir/table.txt"
  timeout 60 "${engine[@]}" "$dir/stock.wasm"
}
check_lockf
