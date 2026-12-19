#!/usr/bin/env bash
set -euo pipefail

# Usage: check-cxx-sysroot.sh C_OR_COMBINED_SYSROOT TARGET [COMPANION_SYSROOT]
scripts=$(cd "$(dirname "$0")" && pwd)
source "$scripts/sysroot-common.sh"
source "$scripts/check-directory-flags.sh"
c_root=${1:?missing C sysroot}
target=${2:?missing target}
cxx_root=${3:-$c_root}
work=$(mktemp -d "$scratch/waffle-cxx-check-XXXXXX")
trap 'rm -rf -- "$work"' EXIT
export TMPDIR="$work" LC_ALL=C
python3 "$scripts/cxx-sysroot-layout.py" "$c_root" "$cxx_root" "$target"
sysroot=$c_root
if [[ ! "$c_root" -ef "$cxx_root" ]]; then
  sysroot="$work/sysroot"
  cp -a "$c_root" "$sysroot"
  cp -a "$cxx_root/." "$sysroot/"
fi

libdir="$sysroot/lib/$target"
check_opendirat
check_directory_flags "$libdir/eh/libc++.a" operations.cpp.o openat 0x25002000
for variant in eh noeh; do
  # Only the instruction column counts. try_table operands may name catch clauses.
  "$sdk/bin/llvm-objdump" -d --no-show-raw-insn "$libdir/$variant"/*.a |
    awk '$1 ~ /^[0-9a-f]+:$/ {print $2}' > "$work/$variant.opcodes"
  test -s "$work/$variant.opcodes"
  if grep -Ex 'try|catch|catch_all|delegate|rethrow|<unknown>' "$work/$variant.opcodes"; then
    echo "FAIL: legacy EH or undecodable instruction in $variant" >&2
    exit 1
  fi
done
grep -Fxq try_table "$work/eh.opcodes"
grep -Fxq throw_ref "$work/eh.opcodes"

common=(--target="$target" --sysroot="$sysroot" -O2 -Wall -Werror)
memory=("-Wl,--max-memory=268435456")
engine=("${WASMTIME:-}" run -W exceptions=y)
if [[ "$target" == *-threads ]]; then
  common+=(-pthread)
  memory=("-Wl,--import-memory,--export-memory,--max-memory=33554432")
  engine=("${WASMTIME_THREADS:-}" run -S threads -W "threads=y,shared-memory=y,exceptions=y")
fi
cxx=("$sdk/bin/clang++" "${common[@]}" -std=c++20)
# Both include orders occur in C++ programs that inspect interface flags.
for first in net/if.h ifaddrs.h; do
  "$sdk/bin/clang++" "${common[@]}" -std=gnu++23 -fsyntax-only -include "$first" -x c++ - <<'EOF'
#include <ifaddrs.h>
#include <net/if.h>
#include <cstdlib>
int flags = IFF_RUNNING;
int (*query)(struct ifaddrs **) = getifaddrs;
void (*release)(struct ifaddrs *) = freeifaddrs;
int (*loads)(double *, int) = getloadavg;
EOF
done
eh=(-fwasm-exceptions -mllvm -wasm-use-legacy-eh=false)
closure=("-Wl,--no-gc-sections,--fatal-warnings,--whole-archive")
echo 'int main() {}' > "$work/main.cpp"
"${cxx[@]}" "${eh[@]}" "$work/main.cpp" "${closure[@]}" \
  "$libdir/eh"/{libc++,libc++abi,libunwind}.a -Wl,--no-whole-archive -lunwind -o "$work/eh.wasm"
"${cxx[@]}" -fno-exceptions "$work/main.cpp" "${closure[@]}" \
  "$libdir/noeh"/{libc++,libc++abi}.a -Wl,--no-whole-archive -o "$work/noeh.wasm"

mkdir "$work/fs"
run_guest() {
  local guest=$1 expected=$2
  if [[ -z "${engine[0]}" ]]; then return; fi
  timeout 120 "${engine[@]}" --dir "$work/fs::/work" "$work/$guest.wasm" > "$work/$guest.out"
  diff -u <(printf '%s\n' "$expected") "$work/$guest.out"
}

expected=$'main\nstatic destructor'
"${cxx[@]}" -fno-exceptions "$scripts/cxx-smoke.cpp" "${memory[@]}" \
  -Wl,-Map,"$work/noeh.map" -o "$work/noeh.wasm"
for archive in libc++.a libc++abi.a; do
  grep -Fq "$libdir/noeh/$archive(" "$work/noeh.map"
done
if grep -F -e "$libdir/eh/" -e "libunwind.a(" "$work/noeh.map"; then
  echo "FAIL: -fno-exceptions linked exception support" >&2
  exit 1
fi
run_guest noeh "$expected"

for mode in regular lto; do
  opt=()
  if [[ "$mode" == lto ]]; then opt=(-flto); fi
  "$sdk/bin/clang" "${common[@]}" "${opt[@]}" -mllvm -wasm-enable-sjlj \
    -mllvm -wasm-use-legacy-eh=false -c "$scripts/cxx-jump.c" -o "$work/jump.o"
  "${cxx[@]}" "${eh[@]}" "${opt[@]}" -mllvm -wasm-enable-sjlj "${memory[@]}" \
    "$scripts/cxx-smoke.cpp" "$work/jump.o" -lunwind -lsetjmp \
    -Wl,-mllvm,-wasm-enable-eh -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false \
    -o "$work/$mode.wasm"
  run_guest "$mode" "$expected"
done

if [[ "$target" == *-threads ]]; then
  "${cxx[@]}" "${eh[@]}" "${memory[@]}" "$scripts/cxx-threads.cpp" -lunwind -o "$work/threads.wasm"
  run_guest threads 'threads joined'
fi
echo "C++ sysroot checks passed for $target."
