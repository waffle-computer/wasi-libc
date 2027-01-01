# Sourced by smoke-test-sysroot.sh. fflush(NULL) and exit in a program with two threads: a thread that
# waits for input doesn't hold back stdout, and fflush(NULL) leaves the seek function of an
# fopencookie stream alone. flush-threads.c prints the same on Linux.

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
  cat <&"$output"
  exec {answers}>&- {output}<&-
  wait "$!" || status=$?
  echo "status $status"
}

check_flush_threads() {
  if [[ $target != *-threads ]]; then return; fi
  local src="$repo_root/scripts/flush-threads.c" dir="$work/flush-threads" name system
  mkdir "$dir"
  "$clang" --target="$target" --sysroot="$sysroot" -pthread -O2 -Wall -Wextra -Werror \
    -Wl,--import-memory,--export-memory,--max-memory=268435456 -Wl,--fatal-warnings \
    "$src" -o "$dir/flush.wasm"
  if [[ -z ${WASMTIME_THREADS:-} ]]; then return; fi

  cc -O2 -pthread "$src" -o "$dir/native"
  for system in linux wasm; do
    local run=("$dir/native")
    if [[ $system == wasm ]]; then
      run=("$WASMTIME_THREADS" run -S threads -W threads=y,shared-memory=y "$dir/flush.wasm")
    fi
    for name in ask_and_flush ask_and_exit; do
      answer_question "$dir/$system-$name" "${run[@]}" "$name"
    done > "$dir/$system.txt"
    timeout 20 "${run[@]}" cookie_seek >> "$dir/$system.txt"
  done
  diff -u "$dir/linux.txt" "$dir/wasm.txt"
}
check_flush_threads
