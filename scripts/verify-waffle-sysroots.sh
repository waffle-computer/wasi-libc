#!/usr/bin/env bash
set -euo pipefail

# Build from the same commit in independent source and scratch directories.
target=${1:?missing target}
llvm_archive=${2:?missing LLVM source archive}
out=${3:?missing output directory}
tag=${4:?missing tag}
commit=${5:?missing commit}
scripts=$(cd "$(dirname "$0")" && pwd)
source "$scripts/sysroot-common.sh"
work=$(mktemp -d "$scratch/waffle-repro-XXXXXX")
trap 'rm -rf -- "$work"' EXIT
c="waffle-sysroot-$tag-$target"
cxx="waffle-cxx-sysroot-$tag-$target"
identity=(--target "$target" --tag "$tag" --commit "$commit")

for dir in "$work/repro-a" "$work/repro-b"; do
  mkdir -p "$dir/src"
  git -C "$scripts/.." archive "$commit" | tar -xf - -C "$dir/src"
  export WASI_LIBC_SCRATCH_ROOT="$dir"
  "$dir/src/scripts/build-waffle-sysroot.sh" "${identity[@]}" \
    --tarball "$dir/$c.tar.gz" --manifest "$dir/$c-manifest.json"
  "$dir/src/scripts/build-waffle-cxx-sysroot.sh" "${identity[@]}" \
    --c-tarball "$dir/$c.tar.gz" --llvm-archive "$llvm_archive" \
    --tarball "$dir/$cxx.tar.gz" --manifest "$dir/$cxx-manifest.json"
done
assets=("$c.tar.gz" "$c-manifest.json" "$cxx.tar.gz" "$cxx-manifest.json")
for asset in "${assets[@]}"; do
  cmp "$work/repro-a/$asset" "$work/repro-b/$asset"
done

mkdir "$work/c" "$work/cxx"
tar -xzf "$work/repro-a/$c.tar.gz" -C "$work/c"
tar -xzf "$work/repro-a/$cxx.tar.gz" -C "$work/cxx"
"$scripts/smoke-test-sysroot.sh" "$work/c/sysroot" "$target"
"$scripts/check-cxx-sysroot.sh" "$work/c/sysroot" "$target" "$work/cxx/sysroot"
mkdir -p "$out"
for asset in "${assets[@]}"; do
  mv "$work/repro-a/$asset" "$out/"
done
