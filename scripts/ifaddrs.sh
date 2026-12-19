# Sourced by smoke-test-sysroot.sh. A snapshot never needs a network call.
check_ifaddrs() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror)
  local source="$repo_root/scripts/ifaddrs.c" sockets="$libdir/waffle-sockets.o"
  local process="$libdir/waffle-process.o" mode inputs guest
  "${cc[@]}" -std=c17 -fsyntax-only -x c - <<'EOF'
#include <net/if.h>
#include <ifaddrs.h>
#include <stdlib.h>
#ifdef IFF_RUNNING
#error "interface flags require BSD or GNU extensions"
#endif
/* Conflict if an unsupported API or an extension leaks into strict C. */
int if_nametoindex, if_indextoname, if_nameindex, if_freenameindex;
int getloadavg, valloc;
EOF
  cc+=(-Wl,--fatal-warnings,--gc-sections,--max-memory=33554432)
  local engine=("${WASMTIME:-}" run -W unknown-imports-trap=y)
  if [[ $target == *-threads ]]; then engine+=(-W threads=y,shared-memory=y); fi
  for mode in stock process sockets combined libc-first whole-archive; do
    guest="$work/interfaces-$mode"
    case $mode in
      stock) inputs=() ;;
      process) inputs=("$process") ;;
      sockets) inputs=(-DSOCKET_PROFILE -DREFUSE_ALLOCATION -Wl,--wrap=calloc "$sockets") ;;
      combined) inputs=(-DSOCKET_PROFILE "$process" "$sockets") ;;
      libc-first) inputs=(-DSOCKET_PROFILE -lc "$sockets") ;;
      whole-archive) inputs=(-DSOCKET_PROFILE -Wl,--whole-archive -lc -Wl,--no-whole-archive "$sockets") ;;
    esac
    "${cc[@]}" "$source" "${inputs[@]}" -Wl,-Map,"$guest.map" -o "$guest.wasm"
    refuse_import '^IMPORT=runtime_net\.' "$guest.wasm" "interface query imported runtime_net"
    if [[ $mode != stock && $mode != process ]]; then
      grep -Fq 'waffle-sockets.o:(getifaddrs)' "$guest.map"
    fi
    if [[ -n ${engine[0]} ]]; then "${engine[@]}" "$guest.wasm"; fi
  done
  if [[ $target != *-threads || -z ${WASMTIME_THREADS:-} ]]; then return; fi
  "${cc[@]}" -pthread -DCHECK_THREADS -DSOCKET_PROFILE "$source" "$sockets" \
    -Wl,--import-memory,--export-memory -o "$work/interfaces-threads.wasm"
  timeout 60 "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y \
    "$work/interfaces-threads.wasm"
}

check_ifaddrs
