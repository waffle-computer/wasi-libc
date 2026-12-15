#!/usr/bin/env bash
set -euo pipefail

# Build a disjoint libc++ companion against a locally built Waffle C sysroot.
# Usage: build-waffle-cxx-sysroot.sh --target TRIPLE --llvm-archive FILE
#   (--c-sysroot DIR | --c-tarball FILE) (--sysroot NEW_DIR | --tarball FILE)
#   [--manifest FILE --tag TAG --commit SHA]
repo=$(cd "$(dirname "$0")/.." && pwd)
source "$repo/scripts/sysroot-common.sh"
source "$repo/scripts/llvm-source.sh"

target_triple=wasm32-wasip1
c_dir=
c_tarball=
llvm_archive=
mode=
output=
manifest=
tag=
commit=
while (($#)); do
  case "$1" in
    --target) target_triple=${2:?missing target} ;;
    --c-sysroot) c_dir=${2:?missing C sysroot} ;;
    --c-tarball) c_tarball=${2:?missing C tarball} ;;
    --llvm-archive) llvm_archive=${2:?missing LLVM archive} ;;
    --sysroot|--tarball)
      if [[ -n "$mode" ]]; then echo "Choose one output" >&2; exit 1; fi
      mode=${1#--}
      output=${2:?missing output} ;;
    --manifest) manifest=${2:?missing manifest path} ;;
    --tag) tag=${2:?missing tag} ;;
    --commit) commit=${2:?missing commit} ;;
    *) echo "Unknown option: $1" >&2; exit 1 ;;
  esac
  shift 2
done
if [[ -z "$mode" || -z "$llvm_archive" || -z "$c_dir$c_tarball" || ( -n "$c_dir" && -n "$c_tarball" ) ]]; then
  echo "Expected --llvm-archive, one of --c-sysroot/--c-tarball and one of --sysroot/--tarball" >&2
  exit 1
fi
if [[ -n "$manifest" && "$mode" != tarball ]]; then
  echo "--manifest requires --tarball" >&2
  exit 1
fi
check_sysroot_target
check_sysroot_build
grep -Fxq "llvm: ${llvm_revision:0:12}" "$sdk/VERSION"
verify_llvm_archive "$llvm_archive"

work=$(mktemp -d "$scratch/waffle-cxx-build-XXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/tmp" "$work/c" "$work/llvm"
export TMPDIR="$work/tmp" TMP="$work/tmp" TEMP="$work/tmp" ZERO_AR_DATE=1 LC_ALL=C TZ=UTC
c_sysroot="$work/c/sysroot"
if [[ -n "$c_tarball" ]]; then
  tar -xzf "$c_tarball" -C "$work/c" sysroot
else
  cp -a "$c_dir" "$c_sysroot"
fi
if [[ ! -f "$c_sysroot/lib/$target_triple/libc.a" || ! -f "$c_sysroot/share/$target_triple/sysroot-outputs.txt" ||
      -n $(find "$c_sysroot" -type l -print -quit) ]]; then
  echo "Expected a symlink-free Waffle C sysroot for $target_triple" >&2
  exit 1
fi

llvm="$work/llvm"
tar -xzf "$llvm_archive" -C "$llvm" --strip-components=1 "llvm-project-$llvm_revision"
patches=("$repo"/patches/llvm/{llvm-pr-168449,llvm-pr-186054,llvm-undo-part-of-194317,llvm-sysroot-pr-209282-and-pr-222747}.patch)
GIT_CEILING_DIRECTORIES="$work" git -C "$llvm" apply "${patches[@]}"
(cd "$llvm" && sha256sum --check <<'LICENSES'
539dd7aed86e8a4f12cbdd0e6c50c189c7d74847e4fecc64ce2c6ee3a01da38b  libcxx/LICENSE.TXT
e2b35be49f7284a45b7baca8fc7b3ab7440e7902392b2528a457816b5bb2a15c  libcxxabi/LICENSE.TXT
b5efebcaca80879234098e52d1725e6d9eb8fb96a19fce625d39184b705f7b6d  libunwind/LICENSE.TXT
LICENSES
)

# Follow WebAssembly/wasi-sdk@cd0673ee define_libcxx_sub. Keep both variants
# static and install outside the C sysroot so neither build can see the other.
resource_dir=$("$sdk/bin/clang" -print-resource-dir)
build_variant() {
  local variant=$1 exceptions=OFF runtimes='libcxx;libcxxabi'
  local build="$work/build-$1" stage="$work/stage-$1" suffix="/$target_triple/$1"
  local flags="--target=$target_triple --sysroot $c_sysroot -resource-dir $resource_dir"
  flags+=" $(prefix_maps "$work" llvm-build) $(prefix_maps "$sdk" wasi-sdk)"
  if [[ "$target_triple" == *-threads ]]; then flags+=" -pthread"; fi
  if [[ "$variant" == eh ]]; then
    exceptions=ON
    runtimes="libunwind;$runtimes"
    flags+=" -fwasm-exceptions -mllvm -wasm-use-legacy-eh=false"
  fi
  local args=() lang
  for lang in C CXX ASM; do
    args+=("-DCMAKE_${lang}_FLAGS=$flags"
      "-DCMAKE_${lang}_ARCHIVE_CREATE=<CMAKE_AR> --format=gnu qcD <TARGET> <OBJECTS>"
      "-DCMAKE_${lang}_ARCHIVE_FINISH=<CMAKE_RANLIB> -D <TARGET>")
  done
  cmake -S "$llvm/runtimes" -B "$build" -G Ninja "${args[@]}" \
    -DCMAKE_SYSTEM_NAME=WASI -DCMAKE_SYSTEM_VERSION=1 -DCMAKE_SYSTEM_PROCESSOR=wasm32 \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=OFF \
    -DCMAKE_C_COMPILER="$sdk/bin/clang" -DCMAKE_ASM_COMPILER="$sdk/bin/clang" \
    -DCMAKE_CXX_COMPILER="$sdk/bin/clang++" -DCMAKE_AR="$sdk/bin/llvm-ar" \
    -DCMAKE_RANLIB="$sdk/bin/llvm-ranlib" -DCMAKE_NM="$sdk/bin/llvm-nm" \
    -DCMAKE_C_COMPILER_WORKS=ON -DCMAKE_CXX_COMPILER_WORKS=ON \
    -DCMAKE_C_LINKER_DEPFILE_SUPPORTED=OFF -DCMAKE_CXX_LINKER_DEPFILE_SUPPORTED=OFF \
    -DCMAKE_SYSROOT="$c_sysroot" -DCMAKE_STAGING_PREFIX="$stage" \
    -DCMAKE_INSTALL_INCLUDEDIR="$stage/include$suffix" \
    -DLLVM_ENABLE_RUNTIMES="$runtimes" -DLLVM_COMPILER_CHECKED=ON -DUNIX=ON \
    -DLIBCXX_LIBDIR_SUFFIX="$suffix" -DLIBCXXABI_LIBDIR_SUFFIX="$suffix" \
    -DLIBUNWIND_LIBDIR_SUFFIX="$suffix" \
    -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXXABI_ENABLE_SHARED=OFF -DLIBUNWIND_ENABLE_SHARED=OFF \
    -DLIBCXX_ENABLE_EXCEPTIONS="$exceptions" -DLIBCXXABI_ENABLE_EXCEPTIONS="$exceptions" \
    -DLIBCXXABI_USE_LLVM_UNWINDER="$exceptions" -DLIBUNWIND_USE_COMPILER_RT=ON \
    -DLIBCXX_ENABLE_THREADS=ON -DLIBCXXABI_ENABLE_THREADS=ON -DLIBUNWIND_ENABLE_THREADS=ON \
    -DLIBCXX_HAS_PTHREAD_API=ON -DLIBCXXABI_HAS_PTHREAD_API=ON \
    -DLIBCXX_HAS_EXTERNAL_THREAD_API=OFF -DLIBCXXABI_HAS_EXTERNAL_THREAD_API=OFF \
    -DLIBCXX_HAS_WIN32_THREAD_API=OFF -DLIBCXXABI_HAS_WIN32_THREAD_API=OFF \
    -DLIBCXX_ENABLE_FILESYSTEM=ON -DLIBCXX_ENABLE_ABI_LINKER_SCRIPT=OFF \
    -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXX_HAS_MUSL_LIBC=OFF -DLIBCXX_ABI_VERSION=2 \
    -DLIBCXXABI_SILENT_TERMINATE=ON -DLIBCXX_INCLUDE_BENCHMARKS=OFF \
    -DLIBCXX_INCLUDE_TESTS=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF -DLIBUNWIND_INCLUDE_TESTS=OFF
  cmake --build "$build" --parallel "${WASI_LIBC_JOBS:-$(nproc)}"
  cmake --install "$build" --prefix "$stage" > "$work/install-$variant.log"
}
build_variant eh
build_variant noeh

root="$work/sysroot"
headers="$root/include/c++/v1"
share="$root/share/$target_triple"
mkdir -p "$share/LICENSES" "$root/include/c++"
for component in libcxx libcxxabi libunwind; do
  cp "$llvm/$component/LICENSE.TXT" "$share/LICENSES/$component-LICENSE.TXT"
done
eh="$work/stage-eh/include/$target_triple/eh/c++/v1"
noeh="$work/stage-noeh/include/$target_triple/noeh/c++/v1"
diff -r --exclude=__config_site "$eh" "$noeh"
cp -a "$eh" "$headers"
rm "$headers/__config_site"
for variant in eh noeh; do
  stage="$work/stage-$variant"
  config="include/$target_triple/$variant/c++/v1"
  lib="lib/$target_triple/$variant"
  mkdir -p "$root/$config" "$root/$lib"
  cp "$stage/$config/__config_site" "$root/$config/"
  cp "$stage/$lib"/{libc++,libc++abi,libc++experimental}.a "$root/$lib/"
done
cp "$work/stage-eh/lib/$target_triple/eh/libunwind.a" "$root/lib/$target_triple/eh/"
find "$root" -type f -printf '%P\n' | sort > "$work/outputs"
mv "$work/outputs" "$share/cxx-sysroot-outputs.txt"
normalize_sysroot "$root"
python3 "$repo/scripts/cxx-sysroot-layout.py" "$c_sysroot" "$root" "$target_triple"

mkdir -p "$(dirname "$output")"
if [[ "$mode" == sysroot ]]; then
  mv -T "$root" "$output"
  exit 0
fi
archive_sysroot "$root" "$work/companion.tar.gz"
if [[ -n "$manifest" ]]; then
  commit=${commit:-$(git -C "$repo" rev-parse HEAD)}
  if [[ -z "$c_tarball" ]]; then
    # Directory inputs use the same canonical encoding as the C producer.
    c_tarball="$work/waffle-sysroot-$tag-$target_triple.tar.gz"
    archive_sysroot "$c_sysroot" "$c_tarball"
  fi
  mkdir -p "$(dirname "$manifest")"
  python3 - "$tag" "$commit" "$target_triple" "$c_tarball" "$llvm_revision" \
    "$llvm_source_sha256" "$work" "$output" "${patches[@]}" > "$work/manifest.json" <<'PY'
import hashlib
import json
from pathlib import Path
import sys

tag, commit, target, c_tarball, revision, source_sha, work, output, *patches = sys.argv[1:]
archive = Path(work) / "companion.tar.gz"
lib = Path(work) / "sysroot" / "lib" / target

def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

print(json.dumps({
    "schema": "waffle-cxx-sysroot-manifest/1",
    "repository": "waffle-computer/wasi-libc",
    "tag": tag,
    "commit": commit,
    "target": target,
    "cSysrootAsset": Path(c_tarball).name,
    "cSysrootSha256": sha(c_tarball),
    "llvmRevision": revision,
    "llvmSourceSha256": source_sha,
    "patches": {Path(p).name: sha(p) for p in patches},
    "cxxSysrootAsset": Path(output).name,
    "cxxSysrootBytes": archive.stat().st_size,
    "cxxSysrootSha256": sha(archive),
    "archives": {str(p.relative_to(lib)): sha(p) for p in sorted(lib.glob("*/*.a"))},
}, indent=2))
PY
  mv -f "$work/manifest.json" "$manifest"
fi
mv -f "$work/companion.tar.gz" "$output"
sha256sum "$output"
