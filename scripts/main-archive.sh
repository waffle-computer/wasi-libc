# Sourced by smoke-test-sysroot.sh. libc.a's __main_void references __main_argc_argv strongly, so
# a command whose main(argc, argv) lives in a static archive links it, as crt1's reference to main
# does on Linux. Checks, plain and LTO:
# - main(argc, argv) and main(void) in an archive are extracted and run;
# - a command without main still links: it extracts libc.a's weak __main_argc_argv fallback, which
#   traps, as the call through the old weak reference did;
# - libc.a linked whole under --no-gc-sections links with either main, and the program's
#   main(argc, argv) wins over the fallback;
# - a reactor extracts neither __main_void nor the fallback.
# With WASMTIME set, the guests run.
check_main_archive() {
  local compile=("$clang" --target="$target" --sysroot="$sysroot" -Wall -Werror)
  if [[ $target == *-threads ]]; then compile+=(-pthread); fi
  local cc=("${compile[@]}" -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=()
  if [[ -n ${WASMTIME:-} ]]; then
    engine=("$WASMTIME" run)
    if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  fi
  local dir="$work/main-archive"
  mkdir -p "$dir"
  cat > "$dir/argv-main.c" <<'EOF'
#include <stdio.h>
#include <string.h>
int answer(void);
int main(int argc, char *argv[]) {
  if (argc != 2 || strcmp(argv[1], "alpha") != 0 || answer() != 42) return 1;
  puts("archive main ok");
  return 0;
}
EOF
  cat > "$dir/void-main.c" <<'EOF'
#include <stdio.h>
int answer(void);
int main(void) {
  if (answer() != 42) return 1;
  puts("archive main ok");
  return 0;
}
EOF
  printf 'int answer(void) { return 42; }\n' > "$dir/answer.c"
  printf '__attribute__((export_name("ping"))) int ping(int x) { return x + 1; }\n' \
    > "$dir/reactor.c"

  local opt
  for opt in plain lto; do
    main_archive_links "$opt"
  done
}

# The helpers below see check_main_archive's compile, cc, engine and dir.
main_archive_links() {
  local opt=$1
  local flags=(-O2)
  if [[ $opt == lto ]]; then flags+=(-flto); fi
  local shape
  for shape in argv void; do
    main_archive_extracts "$opt" "$shape"
  done
  main_archive_fallback "$opt"
  for shape in argv void; do
    main_archive_whole_libc "$opt" "$shape"
  done
  main_archive_reactor "$opt"
}

# main(argc, argv) or main(void) in a static archive is extracted and runs.
main_archive_extracts() {
  local opt=$1 shape=$2
  local archive="$dir/lib$shape-main-$opt.a"
  "${compile[@]}" "${flags[@]}" -c "$dir/$shape-main.c" -o "$dir/$shape-main-$opt.o"
  rm -f -- "$archive"
  "$sdk/bin/llvm-ar" rcs "$archive" "$dir/$shape-main-$opt.o"
  local wasm="$dir/$shape-$opt.wasm"
  "${cc[@]}" "${flags[@]}" "$dir/answer.c" "$archive" -Wl,--why-extract="$dir/why" -o "$wasm"
  if ! grep -Fq "$(basename "$archive")($shape-main-$opt.o)" "$dir/why"; then
    echo "FAIL: a $shape main in a static archive was not linked ($opt)" >&2
    exit 1
  fi
  if grep -Fq '__main_argc_argv.c' "$dir/why"; then
    echo "FAIL: a $shape main in a static archive extracted the libc fallback ($opt)" >&2
    exit 1
  fi
  if [[ ${#engine[@]} -gt 0 ]]; then
    diff -u <(echo 'archive main ok') <("${engine[@]}" "$wasm" alpha)
  fi
}

# A command without main links, takes the libc fallback, and traps.
main_archive_fallback() {
  local opt=$1
  "${cc[@]}" "${flags[@]}" "$dir/answer.c" -Wl,--why-extract="$dir/why" -o "$dir/none-$opt.wasm"
  # wasm-ld names __main_argc_argv "main" here; the second column is the extracted member.
  if ! grep -Fxq "$libdir/libc.a(__main_argc_argv.c.obj)" <<< "$(cut -f2 "$dir/why")"; then
    echo "FAIL: a command without main did not take the libc fallback ($opt)" >&2
    exit 1
  fi
  if [[ ${#engine[@]} -gt 0 ]] && "${engine[@]}" "$dir/none-$opt.wasm" 2> /dev/null; then
    echo "FAIL: a command without main ran to completion ($opt)" >&2
    exit 1
  fi
}

# libc.a linked whole under --no-gc-sections links with either main and runs the program's.
main_archive_whole_libc() {
  local opt=$1 shape=$2
  "${cc[@]}" "${flags[@]}" -Wl,--no-gc-sections "$dir/answer.c" "$dir/$shape-main-$opt.o" \
    -Wl,--whole-archive "$libdir/libc.a" -Wl,--no-whole-archive -o "$dir/whole-$shape-$opt.wasm"
  if [[ ${#engine[@]} -eq 0 ]]; then return; fi
  diff -u <(echo 'archive main ok') \
    <("${engine[@]}" -W unknown-imports-trap=y "$dir/whole-$shape-$opt.wasm" alpha)
}

# A reactor extracts neither __main_void nor the fallback.
main_archive_reactor() {
  local opt=$1
  "${cc[@]}" "${flags[@]}" -mexec-model=reactor "$dir/reactor.c" -Wl,--why-extract="$dir/why" \
    -o "$dir/reactor-$opt.wasm"
  if grep -Eq '__main_(void|argc_argv)\.c' "$dir/why"; then
    echo "FAIL: a reactor extracted __main_void or __main_argc_argv ($opt)" >&2
    exit 1
  fi
}

check_main_archive
