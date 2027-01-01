#!/usr/bin/env bash
# Sourced by smoke-test-sysroot.sh. Verifies hardened TZif v1 to v4 loading,
# RFC 9636 offset bounds, type 0 pre-first-transition handling, zero-dangling
# interned tm_zone/tzname/strftime/wcsftime, bounded nonblocking I/O & fault
# recovery, and threaded generation-guarded reload + fork-during-read safety.
check_tz_hardening() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local run_flags=()
  if [[ "$target" == *-threads ]]; then
    cc+=(-pthread)
    run_flags+=(-W threads=y -W shared-memory=y)
  fi

  "${cc[@]}" "$repo_root/scripts/tz-hardening.c" -o "$work/tz-hardening.wasm"
  "${cc[@]}" \
    -Wl,--wrap=__open_nocancel,--wrap=fstat,--wrap=__read_nocancel,--wrap=__close_nocancel,--wrap=__libc_malloc \
    "$repo_root/scripts/tz-io-faults.c" -o "$work/tz-io-faults.wasm"

  if [[ -n "${WASMTIME:-}" ]]; then
    local tzroot="$work/tz-root"
    mkdir -p "$tzroot/etc" "$tzroot/tmp" "$tzroot/usr/share/zoneinfo/America" \
      "$tzroot/usr/share/zoneinfo/Africa" "$tzroot/usr/share/zoneinfo/Antarctica" \
      "$tzroot/usr/share/zoneinfo/Asia" "$tzroot/usr/share/zoneinfo/Australia" \
      "$tzroot/usr/share/zoneinfo/Europe" "$tzroot/usr/share/zoneinfo/Pacific"

    local dir_args=(--dir "$tzroot::/" --dir "$tzroot::.")
    if [[ -d /usr/share/zoneinfo ]]; then
      dir_args+=(--dir "/usr/share/zoneinfo::/host-zoneinfo")
    fi

    local mode
    for mode in core oversize cap-entries cap-bytes; do
      diff -u <(echo "$mode ok") <(
        timeout 60 "$WASMTIME" run "${run_flags[@]}" "${dir_args[@]}" \
          "$work/tz-hardening.wasm" "$mode"
      )
    done

    diff -u <(echo "io-faults ok") <(
      timeout 60 "$WASMTIME" run "${run_flags[@]}" --dir "$tzroot::/" \
        "$work/tz-io-faults.wasm"
    )
  fi

  if [[ "$target" == *-threads ]]; then
    "$clang" --target="$target" --sysroot="$sysroot" -pthread -O2 -Wall -Werror \
      -D_WAFFLE_CONTINUATION_FORK \
      -Wl,--fatal-warnings,--import-memory,--export-memory,--shared-memory,--max-memory=33554432 \
      -Wl,--wrap=__open_nocancel,--wrap=__read_nocancel,--wrap=__close_nocancel,--wrap=__secs_to_zone_snap \
      "$repo_root/scripts/tz-threaded-races.c" "$libdir/waffle-continuation-fork.o" \
      -o "$work/tz-threaded-races.wasm"

    if [[ -n "${WASMTIME_THREADS:-}" ]]; then
      local rroot="$work/tz-race-root"
      mkdir -p "$rroot/etc" "$rroot/tmp"
      local rmode
      for rmode in stale-cold delayed-transient mktime-snap displaced-tzset fork-parent; do
        # On its own, not inside the diff: the guest still checks after its last line.
        timeout 60 "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y \
          --dir "$rroot::/" "$work/tz-threaded-races.wasm" "$rmode" > "$work/tz-race.out"
        diff -u <(echo "$rmode ok") "$work/tz-race.out"
      done
      timeout 60 "$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y \
        --dir "$rroot::/" "$work/tz-threaded-races.wasm" fork-child
    fi
  fi
}

check_tz_hardening
