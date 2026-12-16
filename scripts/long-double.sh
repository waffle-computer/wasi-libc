# Sourced by smoke-test-sysroot.sh. The default printf and scanf have no long double
# conversions. On reaching one (%La, %Le, %Lf, %Lg and their capitals, in either family), libc
# writes its diagnostic to stderr through fd_write and calls abort(). Text the same call formatted
# before that conversion may already be written; the guest's modes print nothing before it.
# Linked with -lc-printscan-long-double, the guest prints the values. With WASMTIME set, every
# mode runs both ways. The diagnostic does not go through the public write(): a strict C99
# program may define its own write, with any signature, and still link and see the message.
check_long_double() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  if [[ $target == *-threads ]]; then cc+=(-pthread); fi
  "${cc[@]}" "$repo_root/scripts/long-double.c" -o "$work/long-double-default.wasm"
  "${cc[@]}" "$repo_root/scripts/long-double.c" -lc-printscan-long-double \
    -o "$work/long-double-full.wasm"
  long_double_own_write
  if [[ -z ${WASMTIME:-} ]]; then return; fi

  local engine=("$WASMTIME" run)
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  local message='long double conversions (%L) need -lc-printscan-long-double in the link'
  local -A expected=(
    [printf]='printf [1.500000 1.500000e+00 1.5 0x1.8p+0]'
    [snprintf]='snprintf [1.500000e+00]'
    [swprintf]='swprintf [1.5]'
    [sscanf]='sscanf [2.5]'
    [swscanf]='swscanf [2.5]'
  )
  local mode
  for mode in printf snprintf swprintf sscanf swscanf; do
    diff -u <(echo "${expected[$mode]}") <("${engine[@]}" "$work/long-double-full.wasm" "$mode")
    if "${engine[@]}" "$work/long-double-default.wasm" "$mode" > "$work/long-double.out" \
      2> "$work/long-double.err"; then
      echo "FAIL: $mode with a long double conversion did not abort without the library" >&2
      exit 1
    fi
    if [[ -s "$work/long-double.out" ]] || [[ $(head -n 1 "$work/long-double.err") != "$message" ]]; then
      echo "FAIL: $mode without the library did not abort with the diagnostic first:" >&2
      cat "$work/long-double.out" "$work/long-double.err" >&2
      exit 1
    fi
  done
}

# A strict C99 program owns the name write. Links of printf and scanf ignore its definition, and
# the diagnostic still reaches stderr when the program's write would swallow it. Uses
# check_long_double's cc, and engine when it is set.
long_double_own_write() {
  cat > "$work/own-write-other.c" <<'C'
#include <stdio.h>
void write(int ignored) { (void)ignored; }
int main(void) {
  char text[16];
  int value = 0;
  write(0);
  if (snprintf(text, sizeof text, "%d", 7) < 0 || sscanf(text, "%d", &value) != 1) return 1;
  return printf("own write %d\n", value) < 0;
}
C
  cat > "$work/own-write-silent.c" <<'C'
#include <stdio.h>
long write(int fd, const void *data, unsigned long size) { (void)fd, (void)data; return size; }
int main(void) { return printf("[%Lf]\n", 1.5L) < 0; }
C
  "${cc[@]}" -std=c99 "$work/own-write-other.c" -o "$work/own-write-other.wasm"
  "${cc[@]}" -std=c99 "$work/own-write-silent.c" -o "$work/own-write-silent.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi
  local engine=("$WASMTIME" run)
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  diff -u <(echo 'own write 7') <("${engine[@]}" "$work/own-write-other.wasm")
  if "${engine[@]}" "$work/own-write-silent.wasm" 2> "$work/own-write.err"; then
    echo "FAIL: %Lf with the program's own write did not abort" >&2
    exit 1
  fi
  if ! grep -Fxq 'long double conversions (%L) need -lc-printscan-long-double in the link' \
    "$work/own-write.err"; then
    echo "FAIL: the program's own write swallowed the long double diagnostic" >&2
    exit 1
  fi
}

check_long_double
