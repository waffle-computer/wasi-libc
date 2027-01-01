# Sourced by smoke-test-sysroot.sh. fflush(NULL) and exit in a program with two threads: a thread that
# waits for input doesn't hold back stdout, and exit keeps no lock that this thread needs. In the child
# of fork nobody holds the streams of the parent's other threads. fflush(NULL) leaves the seek function
# of an fopencookie stream alone. flush-threads.c prints the same on Linux.

# Prints what COMMAND asks, and answers only then. A question that doesn't come is a failure.
answer_question() { # FOLDER COMMAND...
  local folder=$1 question answers output status=0
  shift
  mkdir "$folder"
  mkfifo "$folder/answers" "$folder/output"
  timeout 60 "$@" < "$folder/answers" > "$folder/output" &
  exec {answers}> "$folder/answers" {output}< "$folder/output"
  if ! IFS= read -r -d '?' -t 20 -u "$output" question; then
    echo "FAIL: no question from ${*: -1}" >&2
    kill "$!" || true
    return 1
  fi
  echo "$question?"
  echo yes >&"$answers"
  exec {answers}>&-
  cat <&"$output"
  exec {output}<&-
  wait "$!" || status=$?
  echo "status $status"
}

check_flush_threads() {
  if [[ $target != *-threads ]]; then return; fi
  local src="$repo_root/scripts/flush-threads.c" dir="$work/flush-threads" name system
  mkdir "$dir"
  "$clang" --target="$target" --sysroot="$sysroot" -pthread -O2 -Wall -Wextra -Werror \
    -D_WAFFLE_CONTINUATION_FORK -I "$repo_root/libc-bottom-half/headers/private" \
    -Wl,--import-memory,--export-memory,--max-memory=268435456 -Wl,--fatal-warnings \
    "$src" "$libdir/waffle-continuation-fork.o" -o "$dir/flush.wasm"
  if [[ -z ${WASMTIME_THREADS:-} ]]; then return; fi

  cc -O2 -pthread "$src" -o "$dir/native"
  mkfifo "$dir/silent"
  for system in linux wasm; do
    local run=("$dir/native")
    if [[ $system == wasm ]]; then
      run=("$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y "$dir/flush.wasm")
    fi
    for name in ask_and_flush ask_and_exit answer_and_exit; do
      answer_question "$dir/$system-$name" "${run[@]}" "$name"
    done > "$dir/$system.txt"
    # Open for writing as well, so that the input neither comes nor ends.
    for name in fork_child inside_getc_and_putc cookie_seek; do
      if ! timeout 20 "${run[@]}" "$name" <> "$dir/silent" >> "$dir/$system.txt"; then
        echo "FAIL: $name on $system" >&2
        exit 1
      fi
    done
  done
  diff -u "$dir/linux.txt" "$dir/wasm.txt"
  # Not compared with the Linux at hand: exit of glibc before 2.38 doesn't wait for the other thread.
  diff -u <(printf 'Copy?\n yes\nyes\nstatus 0\n') \
    <(answer_question "$dir/copy" "${run[@]}" copy_and_exit)
}
check_flush_threads
