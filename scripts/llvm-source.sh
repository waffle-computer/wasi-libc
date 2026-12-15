# wasi-sdk 35.0, LLVM 23.1.6. Cache only this unmodified commit archive.
readonly llvm_revision=5b10d2d74929eae78912771222c9855af97496f4
readonly llvm_source_sha256=cfe017458af992b3412c4a09b8b7a275770b6719af84c155e7007d5b40c3de4e
readonly llvm_url="https://github.com/llvm/llvm-project/archive/$llvm_revision.tar.gz"

verify_llvm_archive() {
  printf '%s  %s\n' "$llvm_source_sha256" "$1" | sha256sum --check
}
