# Sourced by smoke-test-sysroot.sh. Checks:
# - <sys/ioctl.h> has TIOCGPTLCK and Linux's _IO/_IOR/_IOW/_IOWR encoders, and ioctl() hands
#   TIOCGPTLCK's int pointer to the TTY hook;
# - ttyname_r is musl's: it reads /proc/self/fd/N and checks that the name it found is the same
#   file as the descriptor;
# - forkpty and daemon are declared only with -D_WAFFLE_CONTINUATION_FORK and defined only in
#   waffle-continuation-fork.o, which links with or without waffle-process.o.
check_pty() {
  local compile=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror)
  local cc=("${compile[@]}" -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local threads=()
  if [[ $target == *-threads ]]; then threads=(-pthread); fi

  "${cc[@]}" -I"$repo_root/libc-bottom-half/headers/private" "$repo_root/scripts/pty.c" \
    -o "$work/pty.wasm"
  if [[ -n ${WASMTIME:-} ]]; then
    local engine=("$WASMTIME" run)
    if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
    if ! "${engine[@]}" "$work/pty.wasm" > "$work/pty.out"; then
      cat "$work/pty.out" >&2
      echo "FAIL: the PTY guest failed" >&2
      exit 1
    fi
    diff -u <(echo 'pty ok') "$work/pty.out"
  fi

  local name
  for name in forkpty daemon; do
    if printf '#define _GNU_SOURCE\n#include <pty.h>\n#include <unistd.h>\nvoid *p = (void *)%s;\n' \
      "$name" | "${compile[@]}" -fsyntax-only -x c - 2> "$work/pty-decl.err"; then
      echo "FAIL: $name is declared without _WAFFLE_CONTINUATION_FORK" >&2
      exit 1
    fi
    if ! grep -q "undeclared identifier '$name'" "$work/pty-decl.err"; then
      echo "FAIL: the stock $name declaration check failed for another reason:" >&2
      cat "$work/pty-decl.err" >&2
      exit 1
    fi
  done

  cat > "$work/pty-fork.c" <<'EOF'
#define _GNU_SOURCE
#include <pty.h>
#include <unistd.h>
static int (*const open_child)(int *, char *, const struct termios *,
                               const struct winsize *) = forkpty;
static int (*const detach)(int, int) = daemon;
int main(int argc, char **argv) {
  int master = -1;
  (void)argv;
  if (argc > 1) return detach(0, 0);
  return open_child(&master, 0, 0, 0) < 0;
}
EOF
  local fork_cc=("${cc[@]}" "${threads[@]}" -D_WAFFLE_CONTINUATION_FORK "$work/pty-fork.c"
    "$libdir/waffle-continuation-fork.o")
  "${fork_cc[@]}" "$libdir/waffle-process.o" -o "$work/pty-fork-process.wasm"
  "${fork_cc[@]}" -o "$work/pty-fork-alone.wasm"
  local process_info alone_info
  process_info=$(inspect_wasm "$work/pty-fork-process.wasm")
  alone_info=$(inspect_wasm "$work/pty-fork-alone.wasm")
  local import
  for import in 'runtime_proc.setsid:()->(i32)' 'runtime_proc.waitid:'; do
    if ! grep -Fq "IMPORT=$import" <<< "$process_info"; then
      echo "FAIL: forkpty and daemon with waffle-process.o do not import $import" >&2
      exit 1
    fi
    if grep -Fq "IMPORT=$import" <<< "$alone_info"; then
      echo "FAIL: forkpty and daemon without waffle-process.o import $import" >&2
      exit 1
    fi
  done

  printf 'char forkpty(void);\nchar daemon(void);\nint main(void) { return forkpty() + daemon(); }\n' \
    > "$work/pty-probe.c"
  local probe_cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 "${threads[@]}"
    -Wl,--max-memory=268435456 "$work/pty-probe.c")
  # A probe's own signatures differ from the definitions; wasm-ld only warns about that.
  "${probe_cc[@]}" "$libdir/waffle-continuation-fork.o" -o "$work/pty-probe.wasm" \
    2> "$work/pty-probe.err"
  if "${probe_cc[@]}" -o "$work/pty-probe-stock.wasm" 2> "$work/pty-probe-stock.err"; then
    echo "FAIL: a stock link resolves forkpty or daemon without waffle-continuation-fork.o" >&2
    exit 1
  fi
  for name in forkpty daemon; do
    if ! grep -q "undefined symbol: $name\$" "$work/pty-probe-stock.err"; then
      echo "FAIL: the stock $name probe failed for another reason:" >&2
      cat "$work/pty-probe-stock.err" >&2
      exit 1
    fi
  done
}

check_pty
