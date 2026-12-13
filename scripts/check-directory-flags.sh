# Check the actual flags operand of the relocated open call. Variadic openat
# also takes a null argument-list pointer after the flags.
check_directory_flags() {
  local archive=$1 member=$2 callee=$3 flags=$4
  "$sdk/bin/llvm-ar" p "$archive" "$member" > "$work/$member"
  if ! "$sdk/bin/llvm-objdump" -dr --no-show-raw-insn "$work/$member" |
    awk -v callee="$callee+0" -v flags="$((flags))" '
      $2 == "R_WASM_FUNCTION_INDEX_LEB" && $3 == callee {
        calls++
        if (last != "call" || !operand) bad++
      }
      $2 == "call" {
        operand = previous == flags
        if (callee == "openat+0") operand = (previous == 0 && before == flags)
      }
      { before = previous; previous = ($2 == "i32.const" ? $3 : "other"); last = $2 }
      END { exit !calls || bad }
    '; then
    echo "FAIL: $archive($member) must pass $flags to $callee" >&2
    exit 1
  fi
}
check_opendirat() {
  check_directory_flags "$libdir/libc.a" opendirat.c.obj __wasilibc_nocwd_openat_nomode 0x24002004
}
