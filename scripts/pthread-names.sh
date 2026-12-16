# Sourced by smoke-test-sysroot.sh. The threads libc.a defines the naming functions and reaches
# gettid and runtime_proc.thread_id_of weakly, so a stock link names nothing (ENOSYS) and imports
# nothing new. With waffle-process.o they use procfs and check it with runtime_fs.fd_statfs.
check_pthread_names() {
  local process="$libdir/waffle-process.o"
  local src="$repo_root/scripts/pthread-names.c" out="$work/names.wasm"
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
            -Wl,--max-memory=268435456)
  local missing info spec
  if [[ "$target" == *-threads ]]; then
    cc+=(-pthread -Wl,--shared-memory -Wl,--import-memory)
  fi

  if [[ "$target" != *-threads ]]; then
    if "${cc[@]}" -DSELF_ONLY "$src" "$process" -o "$out" 2>"$work/link-names.err"; then
      echo "FAIL: $target unexpectedly provides pthread names" >&2
      exit 1
    fi
    missing=$(sed -n 's/^.*undefined symbol: //p' "$work/link-names.err" | LC_ALL=C sort -u)
    if [[ "$missing" != $'pthread_getname_np\npthread_setname_np' ]]; then
      cat "$work/link-names.err" >&2
      exit 1
    fi
    return
  fi

  # Without the process profile both functions fail with ENOSYS and leave errno alone.
  cat > "$work/names-stock.c" <<'EOF'
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
enum { NAME_SIZE = 16 };
int main(void) {
  char name[NAME_SIZE] = "unchanged";
  errno = EDOM;
  if (pthread_setname_np(pthread_self(), "stock") != ENOSYS) return 1;
  if (pthread_getname_np(pthread_self(), name, sizeof name) != ENOSYS) return 2;
  if (errno != EDOM || strcmp(name, "unchanged")) return 3;
  puts("stock names unavailable");
  return 0;
}
EOF
  "${cc[@]}" -Wl,--export-memory "$work/names-stock.c" -o "$work/names-stock.wasm"
  if grep -Eq '^IMPORT=runtime_(proc|fs)\.' <<< "$(inspect_wasm "$work/names-stock.wasm")"; then
    echo "FAIL: stock pthread names imported a Waffle function" >&2
    exit 1
  fi
  if [[ -n ${WASMTIME_THREADS:-} ]]; then
    diff -u <(echo 'stock names unavailable') \
      <(timeout 120 "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y \
        "$work/names-stock.wasm")
  fi

  # A program that never names a thread must not acquire a peer lookup, a statfs import or a
  # thread launcher just because libc.a defines the naming functions.
  "${cc[@]}" "$work/gettid.c" "$process" -o "$out"
  info=$(inspect_wasm "$out")
  if grep -Eq '^(IMPORT=runtime_proc.thread_id_of:|IMPORT=runtime_fs.fd_statfs:|IMPORT=wasi.thread-spawn:|EXPORT=0:wasi_thread_start:)' <<< "$info"; then
    echo "FAIL: unused pthread naming or startup code retained" >&2
    exit 1
  fi

  # Self-only callers still run in the supervised threads profile. Retain its
  # two entry points explicitly when the source has no pthread_create call.
  for object in self peer; do
    local profile=()
    if [[ "$object" == self ]]; then
      profile+=(-DSELF_ONLY -Wl,--export=__wasi_thread_spawn,--export=wasi_thread_start)
    fi
    "${cc[@]}" "${profile[@]}" "$src" "$process" -o "$out"
    info=$(inspect_wasm "$out")
    for spec in 'IMPORT=runtime_proc.thread_id:()->(i32)' \
                'IMPORT=runtime_proc.thread_id_of:(i32)->(i32)' \
                'IMPORT=runtime_fs.fd_statfs:(i32,i32,i32)->(i32)' \
                'IMPORT=wasi.thread-spawn:(i32)->(i32)' \
                'EXPORT=0:wasi_thread_start:(i32,i32)->()'; do
      if ! grep -Fxq "$spec" <<< "$info"; then
        echo "FAIL: $object naming guest is missing $spec" >&2
        exit 1
      fi
    done
  done
}
check_pthread_names
