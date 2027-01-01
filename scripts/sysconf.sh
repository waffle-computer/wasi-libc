# Sourced by smoke-test-sysroot.sh. Checks that
# - sysconf gives no marker of its table for any name of <unistd.h>, and the page counts are what
#   sysinfo says, or -1 without a host for it;
# - the space for arguments is what the kernel takes, and limits.h has no number for it;
# - libc.a alone imports nothing for the page counts, and waffle-process.o gives them
#   runtime_fs.sysinfo;
# - a program may have its own sysinfo and still use sysconf.
check_sysconf() {
  local src="$repo_root/scripts/sysconf.c" process="$libdir/waffle-process.o" count info
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
            -Wl,--fatal-warnings -Wl,--max-memory=268435456 -I "$work/sysconf"
            -I "$repo_root/libc-bottom-half/headers/private")
  mkdir "$work/sysconf"
  "$clang" --target="$target" --sysroot="$sysroot" -E -dM -include unistd.h -x c /dev/null |
    sed -n 's/^#define \(_SC_[A-Z0-9_]*\) .*/NAME(\1)/p' > "$work/sysconf/names.h"
  count=$(wc -l < "$work/sysconf/names.h")
  if ((count < 100)); then
    echo "FAIL: found only $count names for sysconf" >&2
    exit 1
  fi
  "${cc[@]}" "$src" -o "$work/sysconf-stock.wasm"
  refuse_import '^IMPORT=runtime_' "$work/sysconf-stock.wasm" \
    "libc.a alone imported a Waffle function for sysconf"
  "${cc[@]}" "$src" "$process" -o "$work/sysconf-profile.wasm"

  # Nothing but sysconf asks for the import here.
  "${cc[@]}" -x c - -x none "$process" -o "$work/sysconf-own.wasm" <<'C'
#include <unistd.h>
void sysinfo(void) {}
int main(void) {
  sysinfo();
  return sysconf(_SC_PHYS_PAGES) == 0;
}
C
  info=$(inspect_wasm "$work/sysconf-own.wasm")
  if ! grep -Fxq 'IMPORT=runtime_fs.sysinfo:(i32,i32)->(i32)' <<< "$info"; then
    echo "FAIL: sysconf with waffle-process.o must import runtime_fs.sysinfo" >&2
    grep '^IMPORT=' <<< "$info" >&2
    exit 1
  fi

  if [[ -z ${WASMTIME:-} ]]; then return; fi
  "${cc[@]}" -DFAKE_SYSINFO "$src" -o "$work/sysconf-fake.wasm"
  local engine=("$WASMTIME" run) guest
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  for guest in sysconf-stock sysconf-fake; do
    "${engine[@]}" "$work/$guest.wasm" > "$work/sysconf.out" || { cat "$work/sysconf.out" >&2; exit 1; }
    diff -u <(echo 'sysconf ok') "$work/sysconf.out"
  done
}
check_sysconf
