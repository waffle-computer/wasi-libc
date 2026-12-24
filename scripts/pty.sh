# Sourced by smoke-test-sysroot.sh. Checks:
# - <sys/ioctl.h> has TIOCGPTLCK and Linux's _IO/_IOR/_IOW/_IOWR encoders, and ioctl() hands
#   TIOCGPTLCK's int pointer to the TTY hook;
# - isatty() asks the TTY hook for the terminal's settings and reports its errno, and a program
#   that only prints imports no terminal call;
# - ttyname_r is musl's: it reads /proc/self/fd/N and checks that the name it found is the same
#   file as the descriptor;
# - forkpty and daemon are declared only with -D_WAFFLE_CONTINUATION_FORK. They are libc.a members
#   that reach fork, setsid and waitpid weakly: the continuation profile links the real calls, a
#   stock link fails with ENOSYS before any side effect, a failing fork() leaves daemon()'s caller
#   untouched, and a fork() program that never calls them extracts neither them nor what they call.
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

  printf '#include <stdio.h>\nint main(void) { return puts("text") < 0; }\n' > "$work/prints.c"
  "${cc[@]}" "$work/prints.c" "$libdir/waffle-process.o" -o "$work/prints.wasm"
  refuse_import '^IMPORT=runtime_proc\.tty_' "$work/prints.wasm" \
    "a program that only prints imports a terminal call"
  printf '#include <unistd.h>\nint main(void) { return isatty(0); }\n' > "$work/asks.c"
  "${cc[@]}" "$work/asks.c" "$libdir/waffle-process.o" -o "$work/asks.wasm"
  local asks_info
  asks_info=$(inspect_wasm "$work/asks.wasm")
  if ! grep -Fq 'IMPORT=runtime_proc.tty_ioctl:' <<< "$asks_info"; then
    echo "FAIL: isatty does not ask the terminal" >&2
    exit 1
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
  local fork_cc=("${cc[@]}" "${threads[@]}" -D_WAFFLE_CONTINUATION_FORK "$work/pty-fork.c")
  "${fork_cc[@]}" "$libdir/waffle-process.o" "$libdir/waffle-continuation-fork.o" \
    -o "$work/pty-fork-process.wasm"
  local process_info
  process_info=$(inspect_wasm "$work/pty-fork-process.wasm")
  local import
  for import in 'runtime_proc.setsid:()->(i32)' 'runtime_proc.waitid:' \
    'runtime_proc.fork_reserve:()->(i32)'; do
    if ! grep -Fq "IMPORT=$import" <<< "$process_info"; then
      echo "FAIL: forkpty and daemon in the continuation profile do not import $import" >&2
      exit 1
    fi
  done

  # A stock link gets the libc.a members, which fail with ENOSYS before any side effect.
  "${fork_cc[@]}" -o "$work/pty-fork-stock.wasm"
  refuse_import '^IMPORT=(runtime_proc\.(fork_|tty_|setsid|waitid)|wafflify\.)' "$work/pty-fork-stock.wasm" \
    "stock forkpty and daemon import a fork, terminal or session call"
  "${cc[@]}" "$repo_root/scripts/pty-stock.c" -o "$work/pty-stock.wasm"
  if [[ -n ${WASMTIME:-} ]]; then
    mkdir "$work/pty-stock-dir"
    # pthread_sigmask's runtime_proc.signal_mask import must never be reached.
    if ! "${engine[@]}" -W unknown-imports-trap=y --dir "$work/pty-stock-dir::/work" \
      "$work/pty-stock.wasm" > "$work/pty-stock.out"; then
      cat "$work/pty-stock.out" >&2
      echo "FAIL: the stock forkpty and daemon guest failed" >&2
      exit 1
    fi
    diff -u <(echo 'pty stock ok') "$work/pty-stock.out"
  fi

  # A fork() that fails leaves daemon()'s caller untouched, and forkpty() without waitpid()
  # fails before it opens a terminal.
  "${cc[@]}" -I"$repo_root/libc-bottom-half/headers/private" "$repo_root/scripts/pty-fork-fail.c" \
    -o "$work/pty-fork-fail.wasm"
  if [[ -n ${WASMTIME:-} ]]; then
    mkdir "$work/pty-fork-fail-dir"
    if ! "${engine[@]}" -W unknown-imports-trap=y --dir "$work/pty-fork-fail-dir::/work" \
      "$work/pty-fork-fail.wasm" > "$work/pty-fork-fail.out"; then
      cat "$work/pty-fork-fail.out" >&2
      echo "FAIL: the failing-fork forkpty and daemon guest failed" >&2
      exit 1
    fi
    diff -u <(echo 'pty fork-fail ok') "$work/pty-fork-fail.out"
  fi

  # Linking the continuation object without calling them extracts neither, nor what they call.
  printf '#include <stdlib.h>\n#include <unistd.h>\nint main(int argc, char **argv) {\n  (void)argv;\n  if (argc > 2) abort();\n  return fork() < 0;\n}\n' \
    > "$work/pty-plain-fork.c"
  local gc
  for gc in gc-sections no-gc-sections; do
    "${cc[@]}" "${threads[@]}" -D_WAFFLE_CONTINUATION_FORK "-Wl,--$gc" "$work/pty-plain-fork.c" \
      "$libdir/waffle-continuation-fork.o" "-Wl,--why-extract=$work/pty-plain-$gc.why" \
      -o "$work/pty-plain-$gc.wasm"
    if grep -E '\((forkpty|daemon|waffle-tty|waffle-signal-mask|waffle-signal-ops|waffle-abort)\.c\.obj\)' \
      "$work/pty-plain-$gc.why"; then
      echo "FAIL: a fork() program ($gc) extracted forkpty, daemon or what they call" >&2
      exit 1
    fi
  done
}

check_pty
