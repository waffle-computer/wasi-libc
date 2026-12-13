#!/usr/bin/env bash
set -euo pipefail

# Deterministic builder and packager for Waffle's wasm32-wasip1 and wasm32-wasip1-threads sysroots.
# Usage:
#   build-waffle-sysroot.sh [--target TRIPLE] --sysroot NEW_OUTPUT_DIR
#   build-waffle-sysroot.sh [--target TRIPLE] --tarball OUTPUT.tar.gz [--manifest OUTPUT.json] [--tag TAG] [--commit SHA]
#   build-waffle-sysroot.sh --source-tarball OUTPUT.tar.gz --commit SHA

readonly repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
readonly sdk=${WASI_SDK_PATH:-/work/cache/wasi-sdk-34.0-x86_64-linux}
readonly upstream_revision=2e6fb9d8ee0cdf9e431fbcabe8af3115de000a13
readonly SUPPORTED_TARGETS=(wasm32-wasip1 wasm32-wasip1-threads)
target_triple=wasm32-wasip1
readonly wasi_sdk_version=34.0
readonly wasi_sdk_libc_rev=2e6fb9d8ee0c

if [[ -n "${WASI_LIBC_SCRATCH_ROOT:-}" ]]; then
  readonly scratch=$WASI_LIBC_SCRATCH_ROOT
elif [[ -d /work/tmp && -w /work/tmp ]]; then
  readonly scratch=/work/tmp
else
  readonly scratch=${TMPDIR:-/tmp}
fi

required_sysroot_outputs() {
  REQUIRED_SYSROOT_OUTPUTS=(
    "include/${target_triple}/stdio.h"
    "lib/${target_triple}/crt1-command.o"
    "lib/${target_triple}/crt1-reactor.o"
    "lib/${target_triple}/crt1.o"
    "lib/${target_triple}/libc.a"
    "lib/${target_triple}/libsetjmp.a"
    "lib/${target_triple}/libwasi-emulated-getpid.a"
    "lib/${target_triple}/libwasi-emulated-mman.a"
    "lib/${target_triple}/libwasi-emulated-process-clocks.a"
    "lib/${target_triple}/libwasi-emulated-signal.a"
    "lib/${target_triple}/waffle-continuation-fork.o"
    "lib/${target_triple}/waffle-fork.o"
    "lib/${target_triple}/waffle-locks.o"
    "lib/${target_triple}/waffle-process.o"
    "lib/${target_triple}/waffle-sockets.o"
  )
}

mode=
output=
manifest=
tag=
commit=

while (($# > 0)); do
  case "$1" in
    --target)
      target_triple=${2:?missing --target triple}
      shift 2
      ;;
    --sysroot)
      mode=sysroot
      output=${2:?missing --sysroot path}
      shift 2
      ;;
    --tarball)
      mode=tarball
      output=${2:?missing --tarball path}
      shift 2
      ;;
    --source-tarball)
      mode=source-tarball
      output=${2:?missing --source-tarball path}
      shift 2
      ;;
    --manifest)
      manifest=${2:?missing --manifest path}
      shift 2
      ;;
    --tag)
      tag=${2:?missing --tag value}
      shift 2
      ;;
    --commit)
      commit=${2:?missing --commit sha}
      shift 2
      ;;
    *)
      echo "Unknown argument: $1" >&2
      exit 1
      ;;
  esac
done

if [[ -z "$mode" || -z "$output" ]]; then
  echo "Usage: build-waffle-sysroot.sh (--sysroot DIR | --tarball FILE | --source-tarball FILE --commit SHA)" >&2
  exit 1
fi

if [[ ! " ${SUPPORTED_TARGETS[*]} " =~ " ${target_triple} " ]]; then
  echo "Unsupported --target: $target_triple (expected one of: ${SUPPORTED_TARGETS[*]})" >&2
  exit 1
fi
readonly target_triple
required_sysroot_outputs

if [[ "$mode" == "source-tarball" ]]; then
  if [[ -z "$commit" || ! "$commit" =~ ^[a-f0-9]{40}$ ]]; then
    echo "--source-tarball requires --commit <40-hex SHA>" >&2
    exit 1
  fi
  output_abs=$(realpath -m "$output")
  mkdir -p "$(dirname "$output_abs")"
  tmp_archive="${output_abs}.tmp.$$"
  trap 'rm -f -- "$tmp_archive"' EXIT
  git -C "$repo" archive --format=tar --prefix="wasi-libc-${commit}/" "$commit" \
    | gzip -n -9 > "$tmp_archive"
  mv -f -- "$tmp_archive" "$output_abs"
  trap - EXIT
  sha=$(sha256sum "$output_abs" | cut -d' ' -f1)
  printf 'Source tarball: %s (sha256=%s)\n' "$output_abs" "$sha"
  exit 0
fi

if [[ "$mode" == "sysroot" && ( -e "$output" || -L "$output" ) ]]; then
  echo "Output directory already exists: $output" >&2
  exit 1
fi

if [[ ! -x "$sdk/bin/clang" ]] || ! grep -qx "$wasi_sdk_version" "$sdk/VERSION" || ! grep -qx "wasi-libc: $wasi_sdk_libc_rev" "$sdk/VERSION"; then
  echo "WASI_SDK_PATH must name wasi-sdk $wasi_sdk_version with wasi-libc $wasi_sdk_libc_rev" >&2
  exit 1
fi

for tool in cmake ninja tar gzip sha256sum find; do
  if ! command -v "$tool" >/dev/null; then
    echo "build-waffle-sysroot.sh needs $tool on PATH" >&2
    exit 1
  fi
done

if [[ ! -d "$scratch" || ! -w "$scratch" ]]; then
  echo "Scratch root is not a writable directory: $scratch" >&2
  exit 1
fi

verify_upstream_licenses() {
  local -A expected=(
    ["LICENSE"]="2711a8b5a5cdfef0e639f96c1aca12ae23d7d64a02d0507f1bdf14d2b27bbc3a"
    ["LICENSE-APACHE"]="a60eea817514531668d7e00765731449fe14d059d3249e0bc93b36de45f759f2"
    ["LICENSE-APACHE-LLVM"]="268872b9816f90fd8e85db5a28d33f8150ebb8dd016653fb39ef1f94f2686bc5"
    ["LICENSE-MIT"]="23f18e03dc49df91622fe2a76176497404e46ced8a715d9d2b67a7446571cca3"
    ["libc-bottom-half/cloudlibc/LICENSE"]="c8b789cf5a746611e6300a0cc7750dbf92b61912a709d04e639245f7290656d0"
    ["libc-top-half/musl/COPYRIGHT"]="b870108ec5e7790e9f9919064f1b9421d62d5f9b0e6c230c6adf7ea2da62e97b"
    ["dlmalloc/src/malloc.c"]="9e7ce51d813331ae87ef235f6ca2d5ce2167692e30bb51a173513e3754a67f8f"
    ["fts/musl-fts/COPYING"]="55af87e4017668f54467a3380e7ebbac5e672d8c763bfe95e6fc882a6fdc4046"
  )
  for rel in "${!expected[@]}"; do
    local actual
    actual=$(sha256sum "$repo/$rel" | cut -d' ' -f1)
    if [[ "$actual" != "${expected[$rel]}" ]]; then
      echo "Upstream license file changed: $rel (expected ${expected[$rel]}, got $actual)" >&2
      exit 1
    fi
  done
}

install_license_notices() {
  local sysroot_dir=$1
  local dest="$sysroot_dir/share/$target_triple/LICENSES"
  mkdir -p "$dest"
  cp "$repo/LICENSE" "$dest/LICENSE.txt"
  cp "$repo/LICENSE-APACHE" "$dest/LICENSE-APACHE.txt"
  cp "$repo/LICENSE-APACHE-LLVM" "$dest/LICENSE-APACHE-LLVM.txt"
  cp "$repo/LICENSE-MIT" "$dest/LICENSE-MIT.txt"
  cp "$repo/libc-bottom-half/cloudlibc/LICENSE" "$dest/libc-bottom-half-cloudlibc-LICENSE.txt"
  cp "$repo/libc-top-half/musl/COPYRIGHT" "$dest/libc-top-half-musl-COPYRIGHT.txt"
  head -n 522 "$repo/dlmalloc/src/malloc.c" > "$dest/dlmalloc-src-malloc.c.txt"
  cp "$repo/fts/musl-fts/COPYING" "$dest/fts-musl-fts-COPYING.txt"
  local dlmalloc_header_sha
  dlmalloc_header_sha=$(sha256sum "$dest/dlmalloc-src-malloc.c.txt" | cut -d' ' -f1)
  if [[ "$dlmalloc_header_sha" != "1096a42cd80e41cd7b4fca4d51bb9d022244aed2e9d8f7d638a5b20da2d2c6e7" ]]; then
    echo "dlmalloc header notice digest mismatch: $dlmalloc_header_sha" >&2
    exit 1
  fi
}

verify_and_record_outputs() {
  local sysroot_dir=$1
  for rel in "${REQUIRED_SYSROOT_OUTPUTS[@]}"; do
    if [[ ! -f "$sysroot_dir/$rel" ]]; then
      echo "Missing required sysroot output: $rel" >&2
      exit 1
    fi
  done
  # Optional to consumers, separate from the required outputs common to both targets.
  if [[ "$target_triple" == *-threads && ! -f "$sysroot_dir/lib/$target_triple/libwaffle-pthread-names.a" ]]; then
    echo "Missing threads profile archive: libwaffle-pthread-names.a" >&2
    exit 1
  fi
  local sig_syms
  sig_syms=$("$sdk/bin/llvm-nm" --defined-only --portability --no-sort "$sysroot_dir/lib/$target_triple/libwasi-emulated-signal.a" 2>/dev/null | grep -v -E '^(|.*:)$' || true)
  if [[ -n "$sig_syms" ]]; then
    echo "libwasi-emulated-signal.a must define zero symbols, found: $sig_syms" >&2
    exit 1
  fi
  local symlinks
  symlinks=$(find "$sysroot_dir" -type l)
  if [[ -n "$symlinks" ]]; then
    echo "Sysroot must not contain symlinks: $symlinks" >&2
    exit 1
  fi
  mkdir -p "$sysroot_dir/share/$target_triple"
  printf '%s\n' "${REQUIRED_SYSROOT_OUTPUTS[@]}" | LC_ALL=C sort > "$sysroot_dir/share/$target_triple/sysroot-outputs.txt"
}

verify_upstream_licenses

readonly work=$(mktemp -d "$scratch/waffle-sysroot-build-XXXXXX")
cleanup() {
  rm -rf -- "$work"
}
trap cleanup EXIT

mkdir -p "$work/tmp"
export TMPDIR="$work/tmp" TMP="$work/tmp" TEMP="$work/tmp"
export ZERO_AR_DATE=1
export LC_ALL=C
export TZ=UTC

readonly prefix_flags="-ffile-prefix-map=${repo}=wasi-libc -fmacro-prefix-map=${repo}=wasi-libc -fdebug-prefix-map=${repo}=wasi-libc -ffile-prefix-map=${work}=wasi-libc-build"

cmake -S "$repo" -B "$work/build" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="$sdk/bin/clang" \
  -DCMAKE_ASM_COMPILER="$sdk/bin/clang" \
  -DCMAKE_AR="$sdk/bin/llvm-ar" \
  -DCMAKE_NM="$sdk/bin/llvm-nm" \
  -DCMAKE_RANLIB="$sdk/bin/llvm-ranlib" \
  -DCMAKE_C_FLAGS="$prefix_flags" \
  -DCMAKE_ASM_FLAGS="$prefix_flags" \
  -DCMAKE_C_ARCHIVE_CREATE="<CMAKE_AR> --format=gnu qcD <TARGET> <OBJECTS>" \
  -DCMAKE_C_ARCHIVE_FINISH="<CMAKE_RANLIB> -D <TARGET>" \
  -DTARGET_TRIPLE="$target_triple" \
  -DWASI_SDK_VERSION="$wasi_sdk_version" \
  -DBUILD_SHARED=OFF \
  -DBUILD_TESTS=OFF

cmake --build "$work/build" --target sysroot --parallel "${WASI_LIBC_JOBS:-$(nproc 2>/dev/null || echo 4)}"

readonly built_sysroot="$work/build/sysroot"
install_license_notices "$built_sysroot"
verify_and_record_outputs "$built_sysroot"

# Normalize permissions deterministically before publish or archiving.
find "$built_sysroot" -type d -exec chmod 0755 {} +
find "$built_sysroot" -type f -exec chmod 0644 {} +

readonly output_abs=$(realpath -m "$output")
mkdir -p "$(dirname "$output_abs")"

if [[ "$mode" == "sysroot" ]]; then
  staging_dest="${output_abs}.staging.$$"
  rm -rf -- "$staging_dest"
  cp -a "$built_sysroot" "$staging_dest"
  mv -T "$staging_dest" "$output_abs"
  printf 'Waffle sysroot: %s\n' "$output_abs"
  exit 0
fi

tmp_tarball="${output_abs}.tmp.$$"
tar \
  --sort=name \
  --mtime='UTC 1970-01-01 00:00:00' \
  --owner=0 --group=0 --numeric-owner \
  --format=posix \
  --pax-option='exthdr.name=%d/PaxHeaders/%f,delete=atime,delete=ctime,delete=mtime' \
  -cf - -C "$work/build" sysroot \
  | gzip -n -9 > "$tmp_tarball"
mv -f -- "$tmp_tarball" "$output_abs"

tarball_sha=$(sha256sum "$output_abs" | cut -d' ' -f1)
tarball_bytes=$(stat -c '%s' "$output_abs")

if [[ -n "$manifest" ]]; then
  resolved_commit=${commit:-$(git -C "$repo" rev-parse HEAD)}
  manifest_abs=$(realpath -m "$manifest")
  mkdir -p "$(dirname "$manifest_abs")"
  names_digest=""
  if [[ "$target_triple" == *-threads ]]; then
    names_sha=$(sha256sum "$built_sysroot/lib/$target_triple/libwaffle-pthread-names.a" | cut -d' ' -f1)
    printf -v names_digest '    "libwaffle-pthread-names.a": "%s",\n' "$names_sha"
  fi
  cat > "$manifest_abs" <<EOF
{
  "schema": "waffle-sysroot-manifest/1",
  "repository": "waffle-computer/wasi-libc",
  "tag": "${tag}",
  "commit": "${resolved_commit}",
  "upstreamRevision": "${upstream_revision}",
  "wasiSdkVersion": "${wasi_sdk_version}",
  "wasiSdkLibcRevision": "${wasi_sdk_libc_rev}",
  "target": "${target_triple}",
  "sysrootAsset": "$(basename "$output_abs")",
  "sysrootBytes": ${tarball_bytes},
  "sysrootSha256": "${tarball_sha}",
  "objects": {
    "libc.a": "$(sha256sum "$built_sysroot/lib/$target_triple/libc.a" | cut -d' ' -f1)",
    "libsetjmp.a": "$(sha256sum "$built_sysroot/lib/$target_triple/libsetjmp.a" | cut -d' ' -f1)",
    "waffle-process.o": "$(sha256sum "$built_sysroot/lib/$target_triple/waffle-process.o" | cut -d' ' -f1)",
    "waffle-locks.o": "$(sha256sum "$built_sysroot/lib/$target_triple/waffle-locks.o" | cut -d' ' -f1)",
    "waffle-fork.o": "$(sha256sum "$built_sysroot/lib/$target_triple/waffle-fork.o" | cut -d' ' -f1)",
    "waffle-continuation-fork.o": "$(sha256sum "$built_sysroot/lib/$target_triple/waffle-continuation-fork.o" | cut -d' ' -f1)",
${names_digest}    "waffle-sockets.o": "$(sha256sum "$built_sysroot/lib/$target_triple/waffle-sockets.o" | cut -d' ' -f1)"
  }
}
EOF
fi

printf 'Waffle sysroot tarball: %s (bytes=%s sha256=%s)\n' "$output_abs" "$tarball_bytes" "$tarball_sha"
