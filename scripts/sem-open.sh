# Sourced by smoke-test-sysroot.sh. Named semaphores: what each link imports,
# then the libc half over a scripted kernel. With WASMTIME set the guests run.
check_sem_open() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local source="$repo_root/scripts/sem-open.c" profile="$libdir/waffle-process.o" info

  # Without the profile nothing new is imported, and sem_open is ENOSYS.
  "${cc[@]}" "$source" -o "$work/sem-plain.wasm"
  info=$(inspect_wasm "$work/sem-plain.wasm")
  if grep -E '^IMPORT=runtime_' <<< "$info"; then
    echo "FAIL: sem_open without waffle-process.o imported from the runtime" >&2
    exit 1
  fi

  # Unnamed semaphores link no sem_open member and import nothing new.
  "${cc[@]}" -x c - -x none "$profile" -Wl,--why-extract="$work/sem-why" \
    -o "$work/sem-unnamed.wasm" <<'C'
#include <semaphore.h>
int main(void) {
  sem_t s;
  int value;
  sem_init(&s, 0, 1);
  sem_wait(&s);
  sem_post(&s);
  sem_getvalue(&s, &value);
  return sem_trywait(&s) + value;
}
C
  if grep -E 'sem_(open|unlink)\.c' "$work/sem-why"; then
    echo "FAIL: unnamed semaphores pulled in named semaphore members" >&2
    exit 1
  fi
  info=$(inspect_wasm "$work/sem-unnamed.wasm")
  if grep '^IMPORT=runtime_fs\.sem_' <<< "$info"; then
    echo "FAIL: unnamed semaphores imported a named semaphore call" >&2
    exit 1
  fi

  "${cc[@]}" -x c - -x none "$profile" -o "$work/sem-imports.wasm" <<'C'
#include <fcntl.h>
#include <semaphore.h>
int main(void) {
  sem_t *s = sem_open("x", O_CREAT, 0600, 0);
  int value;
  sem_getvalue(s, &value);
  sem_post(s);
  sem_wait(s);
  sem_close(s);
  return sem_unlink("x") + value;
}
C
  info=$(inspect_wasm "$work/sem-imports.wasm")
  diff -u - <(grep '^IMPORT=runtime_fs\.sem_' <<< "$info" | LC_ALL=C sort) <<'IMPORTS'
IMPORT=runtime_fs.sem_attach:(i32,i32)->(i32)
IMPORT=runtime_fs.sem_detach:(i32)->(i32)
IMPORT=runtime_fs.sem_getvalue:(i32,i32)->(i32)
IMPORT=runtime_fs.sem_post:(i32)->(i32)
IMPORT=runtime_fs.sem_wait:(i32,i32,i64)->(i32)
IMPORTS

  # sem_unlink alone removes a file and needs none of them.
  "${cc[@]}" -x c - -x none "$profile" -o "$work/sem-unlink.wasm" <<'C'
#include <semaphore.h>
int main(void) { return sem_unlink("x"); }
C
  info=$(inspect_wasm "$work/sem-unlink.wasm")
  if grep '^IMPORT=runtime_fs\.sem_' <<< "$info"; then
    echo "FAIL: sem_unlink imported a named semaphore call" >&2
    exit 1
  fi

  "${cc[@]}" -DWITH_PROFILE -I "$repo_root/libc-bottom-half/headers/private" "$source" \
    -Wl,--wrap=__libc_free -o "$work/sem-scripted.wasm"
  if [[ $target == *-threads ]]; then
    "${cc[@]}" "$repo_root/scripts/sem-cancel.c" "$profile" \
      -Wl,--wrap=__waffle_sem_wait_hook -o "$work/sem-cancel.wasm"
  fi
  if [[ -z ${WASMTIME:-} ]]; then return; fi
  local engine=("$WASMTIME" run -W unknown-imports-trap=y)
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  mkdir "$work/sem-shm"
  diff -u <(echo 'sem_open plain ok') <("${engine[@]}" "$work/sem-plain.wasm")
  diff -u <(echo 'sem_open ok') \
    <("${engine[@]}" --dir "$work/sem-shm::/dev/shm" "$work/sem-scripted.wasm")
  if [[ $target == *-threads ]]; then
    diff -u <(echo 'sem_cancel ok') <("${engine[@]}" "$work/sem-cancel.wasm")
  fi
}

check_sem_open
