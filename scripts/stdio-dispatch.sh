# Sourced by smoke-test-sysroot.sh. Proves tagged stdio dispatch and 2-arg qsort keep libc
# function pointers out of table 0, isolate fopencookie and unused stream objects behind weak
# trap stubs, keep fopencookie/qsort callbacks sound under continuation closure, and execute
# every stream type and sort variant cleanly under Wasmtime.
check_stdio_dispatch() {
  local cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
    -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456)
  local engine=("${WASMTIME:-}" run)
  if [[ $target == *-threads ]]; then
    cc+=(-pthread)
    engine+=(-W threads=y,shared-memory=y)
  fi

  local dir="$work/stdio-dispatch"
  mkdir -p "$dir"

  # 1. Ordinary stdio + 2-arg qsort: only the user comparator enters table 0; zero stdio or
  #    wrapper_cmp entries; zero optional stream objects linked.
  cat > "$dir/ordinary.c" <<'EOF'
#include <stdio.h>
#include <stdlib.h>
static int cmp_int(const void *a, const void *b) {
  int x = *(const int *)a, y = *(const int *)b;
  return (x > y) - (x < y);
}
int main(int argc, char **argv) {
  int arr[4] = {3, 1, 4, 2};
  qsort(arr, 4, sizeof(int), cmp_int);
  FILE *f = fopen(argc > 1 ? argv[1] : "out.bin", "w+");
  if (f) {
    fwrite(arr, sizeof(int), 4, f);
    fseek(f, 0, SEEK_SET);
    int back[4] = {0};
    fread(back, sizeof(int), 4, f);
    long pos = ftell(f);
    fclose(f);
    printf("sorted: %d %ld\n", back[0], pos);
  }
  return 0;
}
EOF
  "${cc[@]}" "$dir/ordinary.c" -o "$dir/ordinary.wasm"

  # 2. snprintf-only and sscanf-only: empty table 0 and zero fd_read/fd_seek/fd_close imports.
  cat > "$dir/snprintf.c" <<'EOF'
#include <stdio.h>
int main(int argc, char **argv) {
  char b[32];
  (void)argv;
  return snprintf(b, sizeof b, "%d", argc);
}
EOF
  cat > "$dir/sscanf.c" <<'EOF'
#include <stdio.h>
int main(int argc, char **argv) {
  int x = 0;
  sscanf(argc > 1 ? argv[1] : "42", "%d", &x);
  return x;
}
EOF
  "${cc[@]}" "$dir/snprintf.c" -o "$dir/snprintf.wasm"
  "${cc[@]}" "$dir/sscanf.c" -o "$dir/sscanf.wasm"

  # 3. fopencookie-only: strong cookie overrides link, table 0 holds only the user callbacks,
  #    and zero fd_* imports are pulled.
  cat > "$dir/cookie.c" <<'EOF'
#define _GNU_SOURCE
#include <stdio.h>
static ssize_t cread(void *c, char *b, size_t n) { (void)c; (void)b; return (ssize_t)n; }
static ssize_t cwrite(void *c, const char *b, size_t n) { (void)c; (void)b; return (ssize_t)n; }
static int cseek(void *c, off_t *o, int w) { (void)c; (void)o; (void)w; return 0; }
static int cclose(void *c) { (void)c; return 0; }
int main(void) {
  cookie_io_functions_t fns = {cread, cwrite, cseek, cclose};
  FILE *f = fopencookie(NULL, "r+", fns);
  if (!f) return 1;
  fwrite("hi", 1, 2, f);
  fseek(f, 0, SEEK_SET);
  char b[4];
  fread(b, 1, 2, f);
  return fclose(f);
}
EOF
  "${cc[@]}" "$dir/cookie.c" -o "$dir/cookie.wasm"

  # 4. Continuation fork binaries proving isolation (ordinary) and soundness (cookie + qsort).
  cat > "$dir/fork-ordinary.c" <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
void qsort_r(void *, size_t, size_t, int (*)(const void *, const void *, void *), void *);
typedef int (*cb3_t)(int, int, int);
static int fork_cb3(int a, int b, int c) {
  if (a + b + c == 77) {
    pid_t p = fork();
    if (p == 0) _exit(0);
    return (int)p;
  }
  return a + b + c;
}
static int cmp_int(const void *a, const void *b) {
  int x = *(const int *)a, y = *(const int *)b;
  return (x > y) - (x < y);
}
static volatile cb3_t cb3 = fork_cb3;
int main(int argc, char **argv) {
  int arr[4] = {4, 2, 3, 1};
  qsort(arr, 4, sizeof(int), cmp_int);
  FILE *f = fopen(argc > 1 ? argv[1] : "out.bin", "w");
  if (f) {
    fwrite(arr, sizeof(int), 4, f);
    fclose(f);
  }
  printf("%d\n", arr[0]);
  return argc > 10 ? cb3(argc, 1, 2) : 0;
}
EOF
  cat > "$dir/fork-cookie.c" <<'EOF'
#define _GNU_SOURCE
#include <stdio.h>
#include <unistd.h>
static ssize_t cread(void *c, char *b, size_t n) {
  (void)c; (void)b;
  if (n == 99) {
    pid_t p = fork();
    if (p == 0) _exit(0);
  }
  return 0;
}
int main(void) {
  cookie_io_functions_t fns = {.read = cread};
  FILE *f = fopencookie(NULL, "r", fns);
  char b[8];
  if (f) {
    fread(b, 1, sizeof b, f);
    fclose(f);
  }
  return 0;
}
EOF
  cat > "$dir/fork-qsort.c" <<'EOF'
#define _GNU_SOURCE
#include <stdlib.h>
#include <unistd.h>
void qsort_r(void *, size_t, size_t, int (*)(const void *, const void *, void *), void *);
static int cmp2(const void *a, const void *b) {
  int x = *(const int *)a, y = *(const int *)b;
  if (x == 99) {
    pid_t p = fork();
    if (p == 0) _exit(0);
  }
  return (x > y) - (x < y);
}
static int cmp3(const void *a, const void *b, void *ctx) {
  int x = *(const int *)a, y = *(const int *)b;
  if (ctx && x == 88) {
    pid_t p = fork();
    if (p == 0) _exit(0);
  }
  return (x > y) - (x < y);
}
int main(void) {
  int a[4] = {4, 2, 3, 1};
  int b[4] = {4, 2, 3, 1};
  qsort(a, 4, sizeof(int), cmp2);
  qsort_r(b, 4, sizeof(int), cmp3, a);
  return a[0] + b[0];
}
EOF
  local fork_cc=("${cc[@]}" -D_WAFFLE_CONTINUATION_FORK "$libdir/waffle-continuation-fork.o")
  "${fork_cc[@]}" "$dir/fork-ordinary.c" -o "$dir/fork-ordinary.wasm"
  "${fork_cc[@]}" "$dir/fork-cookie.c" -o "$dir/fork-cookie.wasm"
  "${fork_cc[@]}" "$dir/fork-qsort.c" -o "$dir/fork-qsort.wasm"

  python3 - "$dir" "$objdump" <<'PY'
import re
import subprocess
import sys
from collections import defaultdict, deque

work_dir, objdump = sys.argv[1], sys.argv[2]

def inspect(path):
    data = open(path, "rb").read()
    assert data[:8] == b"\x00asm\x01\x00\x00\x00"
    off = 8
    def u32():
        nonlocal off
        v = 0; s = 0
        while True:
            b = data[off]; off += 1
            v |= (b & 0x7f) << s
            if not (b & 0x80): return v
            s += 7
    def rstr():
        nonlocal off
        n = u32(); s = data[off:off+n].decode(); off += n; return s
    vmap = {0x7f: "i32", 0x7e: "i64", 0x7d: "f32", 0x7c: "f64", 0x7b: "v128", 0x70: "funcref"}
    types, func_types, imports, table0 = [], [], [], []
    names = {}
    imp_funcs = 0
    while off < len(data):
        sid = data[off]; off += 1
        slen = u32(); send = off + slen
        if sid == 0 and rstr() == "name":
            while off < send:
                sub = data[off]; off += 1
                sublen = u32(); subend = off + sublen
                if sub == 1:
                    for _ in range(u32()):
                        fi = u32(); fn = rstr()
                        names[fi] = fn
                off = subend
        elif sid == 1:
            for _ in range(u32()):
                assert data[off] == 0x60; off += 1
                np = u32(); ps = [vmap.get(data[off+i], hex(data[off+i])) for i in range(np)]; off += np
                nr = u32(); rs = [vmap.get(data[off+i], hex(data[off+i])) for i in range(nr)]; off += nr
                types.append(f"({','.join(ps)})->({','.join(rs)})")
        elif sid == 2:
            for _ in range(u32()):
                m = rstr(); n = rstr(); k = data[off]; off += 1
                if k == 0:
                    ti = u32(); func_types.append(ti)
                    imports.append(f"{m}.{n}")
                    names.setdefault(imp_funcs, f"{m}.{n}")
                    imp_funcs += 1
                elif k == 1:
                    off += 1; fl = data[off]; off += 1; u32()
                    if fl & 1: u32()
                elif k == 2:
                    fl = data[off]; off += 1; u32()
                    if fl & 1: u32()
                elif k == 3:
                    off += 2
                elif k == 4:
                    off += 1; u32()
        elif sid == 3:
            for _ in range(u32()):
                func_types.append(u32())
        elif sid == 9:
            for _ in range(u32()):
                flags = u32()
                assert flags == 0, f"unexpected elem flags {flags}"
                assert data[off] == 0x41; off += 1
                u32()
                assert data[off] == 0x0b; off += 1
                for _ in range(u32()):
                    table0.append(u32())
        off = send

    dis = subprocess.check_output([objdump, "-d", path], text=True)
    direct = defaultdict(set)
    indirect = defaultdict(set)
    cur = None
    for line in dis.splitlines():
        m = re.match(r"^[0-9a-f]+\s+<([^>]+)>:", line)
        if m:
            cur = m.group(1)
            continue
        if cur is None:
            continue
        cm = re.search(r"\bcall\s+(\d+)\b", line)
        if cm:
            direct[cur].add(int(cm.group(1)))
        im = re.search(r"\bcall_indirect\s+(\d+)\b", line)
        if im:
            indirect[cur].add(types[int(im.group(1))])

    t0_names = [names.get(fi, f"func_{fi}") for fi in table0]
    all_names = set(names.values())
    return {
        "types": types,
        "func_types": func_types,
        "imports": imports,
        "table0": table0,
        "t0_names": t0_names,
        "names": names,
        "all_names": all_names,
        "direct": direct,
        "indirect": indirect,
    }

def closure_from_suspend(info):
    names = info["names"]
    name_to_idx = {v: k for k, v in names.items()}
    suspend_idx = None
    for idx, nm in names.items():
        if nm == "wafflify.suspend" or nm == "__wafflify_suspend":
            suspend_idx = idx
            break
    assert suspend_idx is not None, "missing wafflify.suspend import"
    rev_direct = defaultdict(set)
    for caller_name, callees in info["direct"].items():
        ci = name_to_idx.get(caller_name)
        if ci is None:
            continue
        for callee in callees:
            rev_direct[callee].add(ci)
    callers_of_sig = defaultdict(set)
    for caller_name, sigs in info["indirect"].items():
        ci = name_to_idx.get(caller_name)
        if ci is None:
            continue
        for s in sigs:
            callers_of_sig[s].add(ci)
    t0_set = set(info["table0"])
    closed = {suspend_idx}
    q = deque([suspend_idx])
    while q:
        f = q.popleft()
        for caller in rev_direct[f]:
            if caller not in closed:
                closed.add(caller)
                q.append(caller)
        if f in t0_set:
            sig = info["types"][info["func_types"][f]]
            for caller in callers_of_sig[sig]:
                if caller not in closed:
                    closed.add(caller)
                    q.append(caller)
    return {names.get(i, f"func_{i}") for i in closed}

# Check 1: ordinary binary
ord_info = inspect(f"{work_dir}/ordinary.wasm")
assert ord_info["t0_names"] == ["cmp_int"], f"unexpected ordinary table0: {ord_info['t0_names']}"
for fn, sigs in ord_info["indirect"].items():
    assert sigs == {"(i32,i32)->(i32)"}, f"unexpected call_indirect in {fn}: {sigs}"
for forbidden in ("fopencookie", "fmemopen", "open_memstream", "open_wmemstream",
                  "vsnprintf", "vsscanf", "vswprintf", "vswscanf", "__wasi_stdio_wcsto_init",
                  "wrapper_cmp"):
    assert forbidden not in ord_info["all_names"], f"ordinary linked unused symbol {forbidden}"

# Check 2: snprintf-only & sscanf-only
for name in ("snprintf", "sscanf"):
    si = inspect(f"{work_dir}/{name}.wasm")
    assert si["t0_names"] == [], f"{name} polluted table0: {si['t0_names']}"
    assert not si["indirect"], f"{name} kept call_indirect: {dict(si['indirect'])}"
    for imp in ("wasi_snapshot_preview1.fd_read", "wasi_snapshot_preview1.fd_seek",
                "wasi_snapshot_preview1.fd_close"):
        assert imp not in si["imports"], f"{name} unexpectedly imported {imp}"

# Check 3: fopencookie-only
ck_info = inspect(f"{work_dir}/cookie.wasm")
assert set(ck_info["t0_names"]) == {"cread", "cwrite", "cseek", "cclose"}, (
    f"unexpected cookie table0: {ck_info['t0_names']}"
)
for imp in ck_info["imports"]:
    assert not imp.startswith("wasi_snapshot_preview1.fd_"), f"cookie imported fd op {imp}"
for sym in ("__wasi_stdio_cookie_read", "__wasi_stdio_cookie_write",
            "__wasi_stdio_cookie_seek", "__wasi_stdio_cookie_close"):
    assert sym in ck_info["indirect"], f"cookie strong override {sym} missing call_indirect"

# Check 4: continuation closure isolation & soundness
fo_cl = closure_from_suspend(inspect(f"{work_dir}/fork-ordinary.wasm"))
for isolated in ("vfprintf", "fwrite", "fflush", "fclose", "__stdio_exit",
                 "__wasi_stdio_write", "__wasi_stdio_close", "qsort"):
    assert isolated not in fo_cl, f"ordinary closure leaked {isolated}: {sorted(fo_cl)}"

fc_cl = closure_from_suspend(inspect(f"{work_dir}/fork-cookie.wasm"))
for required in ("cread", "__wasi_stdio_cookie_read", "__wasi_stdio_read", "fread"):
    assert required in fc_cl, f"cookie closure missed {required}: {sorted(fc_cl)}"

fq_cl = closure_from_suspend(inspect(f"{work_dir}/fork-qsort.wasm"))
for required in ("cmp2", "cmp3", "qsort", "__qsort_r"):
    assert required in fq_cl, f"qsort closure missed {required}: {sorted(fq_cl)}"
PY

  # 5. Runtime conformance checks under Wasmtime.
  "${cc[@]}" "$repo_root/scripts/stdio-dispatch.c" -o "$dir/stdio-dispatch.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi

  mkdir -p "$dir/run"
  diff -u <(echo 'all ok') <("${engine[@]}" --dir "$dir/run::." "$dir/stdio-dispatch.wasm" all)
  diff -u <(printf 'line1\nline2\n') \
    <("${engine[@]}" --dir "$dir/run::." "$dir/stdio-dispatch.wasm" stdout-default)
  diff -u <(printf 'kept-lbf\n') \
    <("${engine[@]}" --dir "$dir/run::." "$dir/stdio-dispatch.wasm" stdout-setvbuf)
  diff -u <(printf '') \
    <("${engine[@]}" --dir "$dir/run::." "$dir/stdio-dispatch.wasm" freopen-stdout)
}

check_stdio_dispatch
