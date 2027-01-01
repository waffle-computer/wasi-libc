# Sourced by smoke-test-sysroot.sh. Inspect unwrapped links separately from
# the Wasmtime guest so --wrap cannot hide an ABI or section collection bug.
check_shared_memory() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    "-Wl,--gc-sections,--fatal-warnings,--max-memory=33554432")
  local source="$repo_root/scripts/shared-memory.c"
  local std info
  for std in -std=c89 -ansi; do
    "$clang" --target="$target" --sysroot="$sysroot" "$std" -pedantic -Werror \
      -D_WASI_EMULATED_MMAN -D_GNU_SOURCE -x c -fsyntax-only - <<'C'
#include <fcntl.h>
#include <sys/mman.h>
int probe(void *p) {
  return memfd_create("pool", MFD_CLOEXEC | MFD_ALLOW_SEALING) +
         msync(p, 4096, MS_SYNC) + madvise(p, 4096, MADV_NORMAL) +
         posix_madvise(p, 4096, POSIX_MADV_NORMAL) + mlock(p, 4096) +
         munlock(p, 4096) + (mremap(p, 4096, 8192, MREMAP_MAYMOVE) == MAP_FAILED);
}
C
  done

  "${cc[@]}" "$source" -lwasi-emulated-mman -o "$work/shm-stock.wasm"
  info=$(inspect_wasm "$work/shm-stock.wasm")
  if grep -E '^IMPORT=runtime_' <<< "$info"; then
    echo "FAIL: stock shared memory guest retained Waffle imports" >&2
    exit 1
  fi

  local profile="$libdir/waffle-process.o"
  "${cc[@]}" -D_GNU_SOURCE -D_WASI_EMULATED_MMAN -x c - -x none "$profile" \
    -o "$work/memfd.wasm" <<'C'
#include <sys/mman.h>
int main(void) { return memfd_create("pool", 0); }
C
  info=$(inspect_wasm "$work/memfd.wasm")
  diff -u <(echo 'IMPORT=runtime_fs.memfd_create:(i32,i32,i32,i32)->(i32)') \
    <(grep '^IMPORT=runtime_fs\.' <<< "$info")

  "${cc[@]}" -D_GNU_SOURCE -D_WASI_EMULATED_MMAN -x c - -x none "$profile" \
    -lwasi-emulated-mman -o "$work/shm-imports.wasm" <<'C'
#include <fcntl.h>
#include <sys/mman.h>
int main(void) {
  int fd = memfd_create("pool", MFD_ALLOW_SEALING);
  if (fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK)) return 1;
  if (fcntl(fd, F_GET_SEALS) != F_SEAL_SHRINK) return 1;
  return munmap(mmap(0, 1, PROT_WRITE, MAP_SHARED, fd, 0), 1);
}
C
  info=$(inspect_wasm "$work/shm-imports.wasm")
  diff -u - <(grep '^IMPORT=runtime_fs\.' <<< "$info" | LC_ALL=C sort) <<'IMPORTS'
IMPORT=runtime_fs.fd_add_seals:(i32,i32)->(i32)
IMPORT=runtime_fs.fd_get_seals:(i32,i32)->(i32)
IMPORT=runtime_fs.memfd_create:(i32,i32,i32,i32)->(i32)
IMPORT=runtime_fs.mmap_shared:(i32,i32,i64,i32,i32,i32,i32,i32,i32,i32,i32)->(i32)
IMPORTS

  "${cc[@]}" -DWITH_PROFILE -I "$repo_root/libc-bottom-half/headers/private" \
    "$source" "$repo_root/scripts/shared-mappings.c" "$profile" -lwasi-emulated-mman \
    -Wl,--wrap=__waffle_runtime_fs_memfd_create,--wrap=__waffle_runtime_fs_fd_get_seals \
    -Wl,--wrap=__waffle_runtime_fs_fd_add_seals,--wrap=__waffle_runtime_fs_mmap_shared \
    -Wl,--wrap=free,--wrap=posix_memalign,--wrap=__pread_nocancel \
    -Wl,--wrap=ftruncate,--wrap=__close_nocancel,--wrap=close \
    -o "$work/shm-profile.wasm"
  "${cc[@]}" -I "$repo_root/libc-bottom-half/headers/private" \
    "$repo_root/scripts/shared-overlap.c" -lwasi-emulated-mman \
    -Wl,--wrap=free,--wrap=posix_memalign -o "$work/shm-overlap.wasm"
  if [[ -n "${WASMTIME:-}" ]]; then
    local engine=("$WASMTIME" run)
    if [[ "$target" == *-threads ]]; then
      engine+=(-W "threads=y,shared-memory=y")
    fi
    mkdir "$work/shm"
    "${engine[@]}" --dir "$work/shm::/dev/shm" "$work/shm-stock.wasm"
    "${engine[@]}" -W unknown-imports-trap=y "$work/shm-profile.wasm"
    timeout 120 "${engine[@]}" "$work/shm-overlap.wasm"
  fi
  if [[ "$target" == *-threads && -n "${WASMTIME_THREADS:-}" ]]; then
    "${cc[@]}" -pthread -I "$repo_root/libc-bottom-half/headers/private" \
      "$repo_root/scripts/shared-race.c" "$libdir/waffle-continuation-fork.o" -lwasi-emulated-mman \
      -Wl,--wrap=free,--wrap=posix_memalign,--wrap=__wasilibc_futex_wait \
      -Wl,--import-memory,--export-memory,--shared-memory -o "$work/shm-race.wasm"
    timeout 120 "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y \
      "$work/shm-race.wasm"
  fi
  # Children with a copy of the memory. Only the host of the fork-call guest makes one.
  if [[ "$target" == *-threads ]]; then
    "${cc[@]}" -pthread -I "$repo_root/libc-bottom-half/headers/private" \
      "$repo_root/scripts/fork-mappings.c" -lwasi-emulated-mman \
      -Wl,--import-memory,--export-memory,--max-memory=33554432 -o "$work/fork-mappings.wasm"
    diff -u <(echo 'fork mappings ok') \
      <(timeout 60 node "$repo_root/scripts/fork-call-host.mts" "$work/fork-mappings.wasm")
  fi
}

check_shared_memory
