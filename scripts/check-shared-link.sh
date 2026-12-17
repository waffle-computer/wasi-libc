#!/usr/bin/env bash
set -euo pipefail

# Links libc.so and the libraries beside it for wasm32-wasip1. The Waffle sysroots are static, so
# no other build sees a library that uses a hidden function of libc.so. wasm32-wasip1-threads has
# no shared libraries.

readonly repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
source "$repo/scripts/sysroot-common.sh"
readonly target_triple=wasm32-wasip1 mode=shared-link
check_sysroot_build

readonly work=$(mktemp -d "$scratch/waffle-shared-link-XXXXXX")
trap 'rm -rf -- "$work"' EXIT

cmake -S "$repo" -B "$work" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="$sdk/bin/clang" \
  -DTARGET_TRIPLE="$target_triple" \
  -DWASI_SDK_VERSION="$wasi_sdk_build_version" \
  -DBUILD_SHARED=ON \
  -DBUILD_TESTS=OFF
cmake --build "$work" --target sysroot --parallel "${WASI_LIBC_JOBS:-$(nproc 2>/dev/null || echo 4)}"

readonly libdir="$work/sysroot/lib/$target_triple"
for name in c wasi-emulated-mman; do
  if [[ ! -f "$libdir/lib$name.so" ]]; then
    echo "FAIL: -DBUILD_SHARED=ON did not build lib$name.so" >&2
    exit 1
  fi
done
printf 'Linked: %s\n' "$(cd "$libdir" && echo *.so)"
