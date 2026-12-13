# wasi-sdk 34.0, LLVM 23.1.0. Cache only this unmodified commit archive.
readonly llvm_revision=895aa2c896ada719451be2e3673c83da8ddf1141
readonly llvm_source_sha256=aa428add21933cad2286f344ea14dcb731e05e6c7112787c41c15aa5f4508c0a
readonly llvm_url="https://github.com/llvm/llvm-project/archive/$llvm_revision.tar.gz"

verify_llvm_archive() {
  printf '%s  %s\n' "$llvm_source_sha256" "$1" | sha256sum --check
}
