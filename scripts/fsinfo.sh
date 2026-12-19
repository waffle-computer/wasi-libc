# Sourced by smoke-test-sysroot.sh. statfs, fstatfs, statvfs, fstatvfs and sysinfo link from
# libc.a and fail with ENOSYS there; waffle-process.o gives them runtime_fs.path_statfs, fd_statfs
# and sysinfo, and only the calls a program makes keep their imports. mount, umount and umount2
# fail with EPERM and the utmp database is empty. The recording guest checks the records libc
# passes on and statvfs derives.
check_fsinfo() {
  local compile=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
                 -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local src="$repo_root/scripts/fsinfo.c" signature
  "${compile[@]}" "$src" -o "$work/fsinfo-stock.wasm"
  "${compile[@]}" "$src" "$libdir/waffle-process.o" -o "$work/fsinfo-profile.wasm"
  "${compile[@]}" -DRECORD_FSINFO -I"$repo_root/libc-bottom-half/headers/private" "$src" \
    -o "$work/fsinfo-hooks.wasm"
  refuse_import '^IMPORT=runtime_' "$work/fsinfo-stock.wasm" \
    "stock statfs, sysinfo, mount or utmp imported a Waffle function"
  # No other statistics call should be necessary to select the hook.
  echo '#include <stdlib.h>
int main(void) { double a; return getloadavg(&a, 1) != 1; }' > "$work/load.c"
  "${compile[@]}" -D_BSD_SOURCE "$work/load.c" "$libdir/waffle-process.o" -o "$work/load.wasm"
  local load_info
  load_info=$(inspect_wasm "$work/load.wasm")
  grep -Fxq 'IMPORT=runtime_fs.sysinfo:(i32,i32)->(i32)' <<< "$load_info"
  refuse_import '^IMPORT=runtime_fs.(path_statfs|fd_statfs):' "$work/load.wasm" \
    "getloadavg retained unrelated statistics"
  local profile
  profile=$(inspect_wasm "$work/fsinfo-profile.wasm")
  for signature in 'path_statfs:(i32,i32,i32,i32,i32,i32)->(i32)' 'fd_statfs:(i32,i32,i32)->(i32)' \
                   'sysinfo:(i32,i32)->(i32)'; do
    if ! grep -Fxq "IMPORT=runtime_fs.$signature" <<< "$profile"; then
      echo "FAIL: the profile's statistics lack runtime_fs.$signature" >&2
      exit 1
    fi
    if grep -Fq "IMPORT=runtime_fs.${signature%%:*}:" <<< "$profile_info"; then
      echo "FAIL: command profile retained unused runtime_fs.$signature" >&2
      exit 1
    fi
  done
  if [[ -z ${WASMTIME:-} ]]; then return; fi
  local engine=("$WASMTIME" run)
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  mkdir -p "$work/fsinfo/sub"
  local guest
  for guest in fsinfo-stock fsinfo-hooks; do
    diff -u <(echo 'fsinfo ok') <("${engine[@]}" --dir "$work/fsinfo::/w" "$work/$guest.wasm")
  done
}

check_fsinfo
