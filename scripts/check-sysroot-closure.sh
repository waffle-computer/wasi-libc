#!/usr/bin/env bash
set -euo pipefail

# Link-closure proofs for a built Waffle sysroot.
# Usage: check-sysroot-closure.sh SYSROOT_DIR [wasm32-wasip1|wasm32-wasip1-threads]
#
# 1. Stock archives link on their own. Opt-in profiles link with their declared
#    dependencies. --no-gc-sections makes wasm-ld report undefined symbols in code the program
#    never calls, which an ordinary link drops, so an archive member that needs an opt-in object
#    fails here instead of in the first program that calls it.
# 2. Every function a public header declares links. Build systems probe for functions by
#    compiling against the headers alone (CPython's PY_CHECK_FUNC, for one), so a declaration
#    the stock link cannot resolve turns into a link error in the program. libc.a is the only
#    library clang links by default; every declared function it lacks is recorded in
#    scripts/link-surface/<target>.txt with the objects and archives that define it, or "-" when
#    nothing does (gaps inherited from upstream wasi-libc). The file must match exactly, so a
#    function moving into an opt-in object shows up in review, and CI rejects new "-" lines.

readonly sysroot=${1:?Usage: check-sysroot-closure.sh SYSROOT_DIR [TARGET]}
readonly target=${2:-wasm32-wasip1}
readonly sdk=${WASI_SDK_PATH:-/work/cache/wasi-sdk-35.0-x86_64-linux}
readonly clang="$sdk/bin/clang"
readonly nm="$sdk/bin/llvm-nm"
readonly libdir="$sysroot/lib/$target"
readonly includedir="$sysroot/include/$target"
readonly surface="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/link-surface/$target.txt"

if [[ -n "${WASI_LIBC_SCRATCH_ROOT:-}" ]]; then
  readonly scratch=$WASI_LIBC_SCRATCH_ROOT
elif [[ -d /work/tmp && -w /work/tmp ]]; then
  readonly scratch=/work/tmp
else
  readonly scratch=${TMPDIR:-/tmp}
fi

work=$(mktemp -d "$scratch/waffle-sysroot-closure-XXXXXX")
readonly work
trap 'rm -rf -- "$work"' EXIT

# --fatal-warnings: a signature mismatch makes wasm-ld replace the call with a trap and warn.
link_flags=(--target="$target" --sysroot="$sysroot" -Wl,--no-gc-sections -Wl,--fatal-warnings
  -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false)
if [[ "$target" == *-threads ]]; then
  link_flags+=(-pthread)
fi

printf 'int main(void) { return 0; }\n' > "$work/main.c"
failed=0

# Only a program that resolves a path in libc links the list of preopens. The process object
# leaves paths to the kernel, so with it a program needs a call to the public lookup for that.
cat > "$work/descriptors.c" <<'EOF'
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
#include <wasi/libc-find-relpath.h>
#include <wasi/libc.h>
int main(void) {
  int fd = 3;
#ifdef USE_PATHS
  char name[4096];
  struct stat st;
  struct statfs fs;
  fd = open("/a", O_RDONLY) + openat(AT_FDCWD, "a", O_RDONLY) + stat("a", &st) +
       access("a", R_OK) + mkdir("b", 0700) + chmod("b", 0755) + rename("/a", "b/a") +
       symlink("a", "b/c") + unlink("b/c") + rmdir("b") + truncate("a", 1) + mkfifo("f", 0600) +
       statfs("/", &fs) + chdir("/") + fchdir(fd) + inotify_add_watch(5, "a", IN_CREATE);
  return !opendir(".") + !getcwd(name, sizeof name) + !realpath("a", name) + !fopen("a", "r") +
         dup2(fd, 4) + dup3(fd, 6, O_CLOEXEC) + __wasilibc_fd_renumber(fd, 5) + close(4);
#endif
#ifdef USE_LOOKUP
  char *relative = 0;
  size_t size = 0;
  const char *prefix;
  fd = __wasilibc_find_relpath_alloc("/a", &prefix, &relative, &size, 1);
#endif
  return dup2(fd, 4) + __wasilibc_fd_renumber(fd, 5) + close(4);
}
EOF
cat > "$work/open.c" <<'EOF'
#include <fcntl.h>
int main(void) { return open("/a", O_RDONLY); }
EOF
guest=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wl,--fatal-warnings)
"${guest[@]}" "$work/open.c" -o "$work/open.wasm"
# Stock open cannot have even the module name for the profile's fd_dup.
if LC_ALL=C grep -aFq runtime_proc "$work/open.wasm"; then
  echo "FAIL: stock open imported runtime_proc" >&2
  exit 1
fi
refuse_preopens() {
  local what=$1
  shift
  "${guest[@]}" "$work/descriptors.c" "$@" -Wl,--why-extract="$work/why" -o "$work/descriptors.wasm"
  if grep -F 'libc.a(preopens.c.obj)' "$work/why"; then
    echo "FAIL: $what pulled in preopens" >&2
    exit 1
  fi
}
refuse_preopens "a path-free stock link"
refuse_preopens "a path-free process link" "$libdir/waffle-process.o"
refuse_preopens "a process link with paths" -DUSE_PATHS "$libdir/waffle-process.o"
# rustc puts libc before the objects of -Clink-arg. The kernel's chdir and fchdir must win there too.
cat > "$work/folder.c" <<'EOF'
#include <fcntl.h>
#include <unistd.h>
int main(void) { return chdir("/") + fchdir(3) + open("a", O_RDONLY) + close(4); }
EOF
"${guest[@]}" "$work/folder.c" -lc "$libdir/waffle-process.o" -Wl,-Map,"$work/folder.map" \
  -o "$work/folder.wasm"
for name in chdir fchdir __wasilibc_resolve_paths; do
  if ! grep -Fq "waffle-process.o:($name)" "$work/folder.map"; then
    echo "FAIL: with libc before the process object, $name is not the kernel's" >&2
    exit 1
  fi
done
# close, renumber and dup2 must keep a list that is there up to date.
require_hooks() {
  local what=$1 hooks=$2 op
  shift 2
  "${guest[@]}" "$work/descriptors.c" "$@" -Wl,-Map,"$work/paths.map" -o "$work/paths.wasm"
  for op in $hooks; do
    if ! grep -Fq "libc.a(preopens.c.obj):(__wasilibc_${op}_preopen_fd)" "$work/paths.map"; then
      echo "FAIL: $what omitted the strong $op hook" >&2
      exit 1
    fi
  done
}
require_hooks "a stock link with a lookup" "close renumber" -DUSE_LOOKUP
require_hooks "a process link with a lookup" "close renumber dup_exact" -DUSE_LOOKUP \
  "$libdir/waffle-process.o"

for archive in "$libdir"/*.a; do
  if ! "$clang" "${link_flags[@]}" "$work/main.c" \
    -Wl,--whole-archive "$archive" -Wl,--no-whole-archive \
    -o "$work/archive.wasm" 2> "$work/link.err"; then
    echo "FAIL: $(basename "$archive") failed the link closure check:" >&2
    grep -v '^>>>' "$work/link.err" >&2
    failed=1
  fi
done

# waffle-fork.o needs waffle-process.o, as wasiBuildConfiguration's fork profile links them.
for objects in waffle-locks.o waffle-process.o waffle-sockets.o \
  waffle-continuation-fork.o waffle-idle-sleep.o \
  "waffle-continuation-fork.o waffle-idle-sleep.o" \
  "waffle-idle-sleep.o waffle-continuation-fork.o" \
  "waffle-process.o waffle-fork.o"; do
  inputs=()
  for object in $objects; do
    inputs+=("$libdir/$object")
  done
  if ! "$clang" "${link_flags[@]}" "$work/main.c" "${inputs[@]}" -lsetjmp \
    -o "$work/object.wasm" 2> "$work/link.err"; then
    echo "FAIL: $objects does not link against the sysroot:" >&2
    grep -v '^>>>' "$work/link.err" >&2
    failed=1
  fi
done

# waffle-main-envp.o bridges __main_argc_argv to 3-argument main(argc, argv, envp).
printf 'int main(int argc, char **argv, char **envp) { return (argc && argv && envp) ? 0 : 1; }\n' > "$work/main-envp.c"
for objects in waffle-main-envp.o "waffle-process.o waffle-main-envp.o"; do
  inputs=()
  for object in $objects; do
    inputs+=("$libdir/$object")
  done
  if ! "$clang" "${link_flags[@]}" "$work/main-envp.c" "${inputs[@]}" \
    -o "$work/main-envp.wasm" 2> "$work/link.err"; then
    echo "FAIL: $objects does not link against a 3-argument main:" >&2
    grep -v '^>>>' "$work/link.err" >&2
    failed=1
  fi
done

(cd "$includedir" && find . -name '*.h' -not -path './bits/*' | sed 's|^\./||' | LC_ALL=C sort |
  sed 's/.*/#include <&>/') > "$work/all-headers.c"
"$clang" --target="$target" --sysroot="$sysroot" -D_GNU_SOURCE -D_ALL_SOURCE \
  -D_WASI_EMULATED_MMAN -D_WASI_EMULATED_PROCESS_CLOCKS -D_WASI_EMULATED_SIGNAL \
  -D_WASI_EMULATED_GETPID -mllvm -wasm-enable-sjlj -Wno-#warnings \
  -Xclang -ast-dump=json -fsyntax-only "$work/all-headers.c" > "$work/ast.json"

mkdir "$work/defined"
for library in "$libdir"/*.a "$libdir"/*.o; do
  "$nm" --defined-only --extern-only --format=just-symbols "$library" 2>/dev/null |
    LC_ALL=C sort -u > "$work/defined/$(basename "$library")"
done

python3 - "$work/ast.json" "$work/defined" "$surface" <<'PY' || failed=1
import json
import pathlib
import sys

ast_path, defined_dir, surface_path = sys.argv[1:]


def is_declaration(node):
    if node.get("kind") != "FunctionDecl" or node.get("isImplicit"):
        return False
    if node.get("storageClass") == "static" or node.get("inline"):
        return False
    if node["name"].startswith("__builtin"):
        return False
    return not any(child.get("kind") == "CompoundStmt" for child in node.get("inner", []))


declared = {n["name"] for n in json.load(open(ast_path)).get("inner", []) if is_declaration(n)}
stock = set()
optional = {}
for path in pathlib.Path(defined_dir).iterdir():
    names = set(path.read_text().split())
    if path.name == "libc.a":
        stock = names
        continue
    optional[path.name] = names
lines = []
for name in sorted(declared - stock):
    owners = sorted(obj for obj, names in optional.items() if name in names)
    lines.append(f"{name} {' '.join(owners) or '-'}")
recorded = [line for line in open(surface_path).read().splitlines() if line]
added = sorted(set(lines) - set(recorded))
removed = sorted(set(recorded) - set(lines))
if added or removed:
    print(f"FAIL: the link surface differs from {surface_path}"
          " (name, then the objects and archives that define it, or - for none):", file=sys.stderr)
    for line in removed:
        print(f"- {line}", file=sys.stderr)
    for line in added:
        print(f"+ {line}", file=sys.stderr)
sys.exit(1 if added or removed else 0)
PY

if [[ "$failed" != 0 ]]; then
  exit 1
fi
echo "Waffle sysroot link closure holds for $target."
