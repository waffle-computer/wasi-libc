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
  cat > "$dir/stub-runtime-proc.c" <<'EOF'
#include <wasi/waffle_signal_modes.h>
#define EXPORT(name) __attribute__((__export_name__(name)))
static int reserve_rc, suspend_rc, resume_rc;
static int events[32];
static int event_count;
static void mark(int event) {
  if (event_count < 32)
    events[event_count++] = event;
}
EXPORT("stub_configure") void stub_configure(int reserve, int suspend, int resume) {
  reserve_rc = reserve;
  suspend_rc = suspend;
  resume_rc = resume;
  event_count = 0;
}
EXPORT("stub_event_count") int stub_event_count(void) { return event_count; }
EXPORT("stub_event") int stub_event(int index) { return events[index]; }
EXPORT("fork_reserve") int fork_reserve(void) {
  mark('R');
  return reserve_rc;
}
EXPORT("fork_resume") int fork_resume(void) {
  mark('M');
  return resume_rc;
}
EXPORT("signal") int signal(int sig, int mode) {
  if (sig == 0 && mode == RP_SIGNAL_CRITICAL_ENTER)
    mark('E');
  else if (sig == 0 && mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH)
    mark('X');
  else
    mark('?');
  return 0;
}
EXPORT("stub_suspend") int stub_suspend(int arena, int len) {
  mark(arena % 16 == 0 && len == 65536 ? 'S' : '!');
  return suspend_rc;
}
EOF
  cat > "$dir/stub-wafflify.c" <<'EOF'
__attribute__((__import_module__("runtime_proc"), __import_name__("stub_suspend")))
int stub_suspend(int arena, int len);
__attribute__((__export_name__("suspend"))) int suspend(int arena, int len) {
  return stub_suspend(arena, len);
}
EOF
  "$clang" --target=wasm32 -O2 -nostdlib -Wall -Werror \
    -I "$repo_root/libc-bottom-half/headers/private" -Wl,--no-entry \
    "$dir/stub-runtime-proc.c" -o "$dir/stub-runtime-proc.wasm"
  "$clang" --target=wasm32 -O2 -nostdlib -Wall -Werror -Wl,--no-entry \
    "$dir/stub-wafflify.c" -o "$dir/stub-wafflify.wasm"

  cat > "$dir/fork-cookie.c" <<'EOF'
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define STUB(name) __attribute__((__import_module__("runtime_proc"), __import_name__(name)))
STUB("stub_configure") void stub_configure(int reserve, int suspend, int resume);
STUB("stub_event_count") int stub_event_count(void);
STUB("stub_event") int stub_event(int index);

#define RESUMED 1
#define CHILD_PID 4242

struct fork_cookie_state {
  const char *data;
  size_t len;
  size_t pos;
  int reads;
  int forked;
  pid_t fork_ret;
  int fork_errno;
};

static ssize_t cread(void *c, char *b, size_t n) {
  struct fork_cookie_state *st = c;
  st->reads++;
  if (!st->forked) {
    st->forked = 1;
    errno = 0;
    st->fork_ret = fork();
    st->fork_errno = errno;
  }
  if (st->pos >= st->len) return 0;
  size_t avail = st->len - st->pos;
  size_t take = avail < 4 ? avail : 4;
  if (take > n) take = n;
  memcpy(b, st->data + st->pos, take);
  st->pos += take;
  return (ssize_t)take;
}

static int trace_matches(const char *want) {
  char trace[33];
  int n = stub_event_count();
  if (n < 0 || n >= 32) return 0;
  for (int i = 0; i < n; i++) trace[i] = (char)stub_event(i);
  trace[n] = '\0';
  return strcmp(trace, want) == 0;
}

static int run_case(int reserve, int resume, pid_t want_ret, int want_errno,
                    const char *want_trace) {
  static const char payload[] = "hello world!";
  struct fork_cookie_state st = {
    .data = payload,
    .len = sizeof(payload) - 1,
    .pos = 0,
    .reads = 0,
    .forked = 0,
    .fork_ret = -99,
    .fork_errno = -99,
  };
  stub_configure(reserve, RESUMED, resume);
  cookie_io_functions_t fns = {.read = cread};
  FILE *f = fopencookie(&st, "r", fns);
  if (!f) return 1;
  char out[16] = {0};
  size_t got = fread(out, 1, 12, f);
  int eof_ch = fgetc(f);
  int is_eof = feof(f);
  int closed = fclose(f);
  if (got != 12 || memcmp(out, payload, 12) != 0) return 2;
  if (eof_ch != EOF || !is_eof || closed != 0) return 3;
  if (st.forked != 1 || st.reads < 3) return 4;
  if (st.fork_ret != want_ret || st.fork_errno != want_errno) return 5;
  if (!trace_matches(want_trace)) return 6;
  return 0;
}

int main(void) {
#ifdef __wasm_atomics__
  const char *refused = "ERX";
  const char *resumed = "ERSMX";
#else
  const char *refused = "R";
  const char *resumed = "RESMX";
#endif
  int rc;
  if ((rc = run_case(-EAGAIN, CHILD_PID, -1, EAGAIN, refused)) != 0) return 10 + rc;
  if ((rc = run_case(0, CHILD_PID, CHILD_PID, 0, resumed)) != 0) return 20 + rc;
  if ((rc = run_case(0, -ENOMEM, -1, ENOMEM, resumed)) != 0) return 30 + rc;
  if ((rc = run_case(0, 0, 0, 0, resumed)) != 0) return 40 + rc;
  return 0;
}
EOF
  cat > "$dir/fork-qsort2.c" <<'EOF'
#define _GNU_SOURCE
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void qsort_r(void *, size_t, size_t, int (*)(const void *, const void *, void *), void *);

#define STUB(name) __attribute__((__import_module__("runtime_proc"), __import_name__(name)))
STUB("stub_configure") void stub_configure(int reserve, int suspend, int resume);
STUB("stub_event_count") int stub_event_count(void);
STUB("stub_event") int stub_event(int index);

#define RESUMED 1
#define CHILD_PID 4242

static int forked;
static pid_t fork_ret;
static int fork_errno;

static int cmp2(const void *a, const void *b) {
  if (!forked) {
    forked = 1;
    errno = 0;
    fork_ret = fork();
    fork_errno = errno;
  }
  int x = *(const int *)a, y = *(const int *)b;
  return (x > y) - (x < y);
}

static int cmp3(const void *a, const void *b, void *ctx) {
  int dir = *(const int *)ctx;
  int x = *(const int *)a, y = *(const int *)b;
  return ((x > y) - (x < y)) * dir;
}

static int trace_matches(const char *want) {
  char trace[33];
  int n = stub_event_count();
  if (n < 0 || n >= 32) return 0;
  for (int i = 0; i < n; i++) trace[i] = (char)stub_event(i);
  trace[n] = '\0';
  return strcmp(trace, want) == 0;
}

static int run_case(int reserve, int resume, pid_t want_ret, int want_errno,
                    const char *want_trace) {
  int arr[16] = {15, 3, 12, 1, 9, 14, 2, 7, 11, 0, 8, 13, 4, 10, 6, 5};
  forked = 0;
  fork_ret = -99;
  fork_errno = -99;
  stub_configure(reserve, RESUMED, resume);
  qsort(arr, 16, sizeof(int), cmp2);
  if (forked != 1 || fork_ret != want_ret || fork_errno != want_errno) return 1;
  if (!trace_matches(want_trace)) return 2;
  for (int i = 0; i < 16; i++) {
    if (arr[i] != i) return 3;
  }
  return 0;
}

int main(void) {
#ifdef __wasm_atomics__
  const char *refused = "ERX";
  const char *resumed = "ERSMX";
#else
  const char *refused = "R";
  const char *resumed = "RESMX";
#endif
  int other[16] = {15, 3, 12, 1, 9, 14, 2, 7, 11, 0, 8, 13, 4, 10, 6, 5};
  int dir = -1;
  qsort_r(other, 16, sizeof(int), cmp3, &dir);
  for (int i = 0; i < 16; i++) {
    if (other[i] != 15 - i) return 1;
  }
  int rc;
  if ((rc = run_case(-EAGAIN, CHILD_PID, -1, EAGAIN, refused)) != 0) return 10 + rc;
  if ((rc = run_case(0, CHILD_PID, CHILD_PID, 0, resumed)) != 0) return 20 + rc;
  if ((rc = run_case(0, -ENOMEM, -1, ENOMEM, resumed)) != 0) return 30 + rc;
  if ((rc = run_case(0, 0, 0, 0, resumed)) != 0) return 40 + rc;
  return 0;
}
EOF
  cat > "$dir/fork-qsort3.c" <<'EOF'
#define _GNU_SOURCE
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void qsort_r(void *, size_t, size_t, int (*)(const void *, const void *, void *), void *);

#define STUB(name) __attribute__((__import_module__("runtime_proc"), __import_name__(name)))
STUB("stub_configure") void stub_configure(int reserve, int suspend, int resume);
STUB("stub_event_count") int stub_event_count(void);
STUB("stub_event") int stub_event(int index);

#define RESUMED 1
#define CHILD_PID 4242

struct q3_ctx {
  int dir;
  int forked;
  pid_t fork_ret;
  int fork_errno;
};

static int cmp2(const void *a, const void *b) {
  int x = *(const int *)a, y = *(const int *)b;
  return (x > y) - (x < y);
}

static int cmp3(const void *a, const void *b, void *ctx) {
  struct q3_ctx *st = ctx;
  if (!st->forked) {
    st->forked = 1;
    errno = 0;
    st->fork_ret = fork();
    st->fork_errno = errno;
  }
  int x = *(const int *)a, y = *(const int *)b;
  return ((x > y) - (x < y)) * st->dir;
}

static int trace_matches(const char *want) {
  char trace[33];
  int n = stub_event_count();
  if (n < 0 || n >= 32) return 0;
  for (int i = 0; i < n; i++) trace[i] = (char)stub_event(i);
  trace[n] = '\0';
  return strcmp(trace, want) == 0;
}

static int run_case(int reserve, int resume, pid_t want_ret, int want_errno,
                    const char *want_trace) {
  int arr[16] = {15, 3, 12, 1, 9, 14, 2, 7, 11, 0, 8, 13, 4, 10, 6, 5};
  struct q3_ctx st = {.dir = -1, .forked = 0, .fork_ret = -99, .fork_errno = -99};
  stub_configure(reserve, RESUMED, resume);
  qsort_r(arr, 16, sizeof(int), cmp3, &st);
  if (st.forked != 1 || st.fork_ret != want_ret || st.fork_errno != want_errno) return 1;
  if (!trace_matches(want_trace)) return 2;
  for (int i = 0; i < 16; i++) {
    if (arr[i] != 15 - i) return 3;
  }
  return 0;
}

int main(void) {
#ifdef __wasm_atomics__
  const char *refused = "ERX";
  const char *resumed = "ERSMX";
#else
  const char *refused = "R";
  const char *resumed = "RESMX";
#endif
  int other[16] = {15, 3, 12, 1, 9, 14, 2, 7, 11, 0, 8, 13, 4, 10, 6, 5};
  qsort(other, 16, sizeof(int), cmp2);
  for (int i = 0; i < 16; i++) {
    if (other[i] != i) return 1;
  }
  int rc;
  if ((rc = run_case(-EAGAIN, CHILD_PID, -1, EAGAIN, refused)) != 0) return 10 + rc;
  if ((rc = run_case(0, CHILD_PID, CHILD_PID, 0, resumed)) != 0) return 20 + rc;
  if ((rc = run_case(0, -ENOMEM, -1, ENOMEM, resumed)) != 0) return 30 + rc;
  if ((rc = run_case(0, 0, 0, 0, resumed)) != 0) return 40 + rc;
  return 0;
}
EOF
  local fork_cc=("${cc[@]}" -D_WAFFLE_CONTINUATION_FORK "$libdir/waffle-continuation-fork.o")
  "${fork_cc[@]}" "$dir/fork-ordinary.c" -o "$dir/fork-ordinary.wasm"
  "${fork_cc[@]}" "$dir/fork-cookie.c" -o "$dir/fork-cookie.wasm"
  "${fork_cc[@]}" "$dir/fork-qsort2.c" -o "$dir/fork-qsort2.wasm"
  "${fork_cc[@]}" "$dir/fork-qsort3.c" -o "$dir/fork-qsort3.wasm"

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
    code_count = None
    body_off_to_idx = {}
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
        elif sid == 10:
            code_count = u32()
            for i in range(code_count):
                body_off_to_idx[off] = imp_funcs + i
                body_size = u32()
                off += body_size
        off = send

    num_def = len(func_types) - imp_funcs
    assert code_count == num_def, f"code count {code_count} != defined funcs {num_def}"

    dis = subprocess.check_output([objdump, "-d", path], text=True)
    direct = defaultdict(set)
    indirect = defaultdict(set)
    cur_idx = None
    seen_funcs = set()
    for line in dis.splitlines():
        m = re.match(r"^([0-9a-f]+)\s+<([^>]+)>:", line)
        if m:
            addr = int(m.group(1), 16)
            if addr in body_off_to_idx:
                cur_idx = body_off_to_idx[addr]
                seen_funcs.add(cur_idx)
                header_name = m.group(2)
                expected_name = names.get(cur_idx)
                if expected_name is not None:
                    assert header_name == expected_name, (
                        f"{path}: func {cur_idx} header <{header_name}> != name section <{expected_name}>"
                    )
            else:
                cur_idx = None
            continue
        if cur_idx is None:
            continue
        cm = re.search(r"\bcall\s+(\d+)\b", line)
        if cm:
            direct[cur_idx].add(int(cm.group(1)))
        im = re.search(r"\bcall_indirect\s+(\d+)\b", line)
        if im:
            indirect[cur_idx].add(types[int(im.group(1))])

    assert len(seen_funcs) == num_def, (
        f"{path}: disassembled {len(seen_funcs)} funcs, expected {num_def}"
    )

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
    suspend_idx = None
    for idx, nm in names.items():
        if nm == "wafflify.suspend" or nm == "__wafflify_suspend":
            suspend_idx = idx
            break
    assert suspend_idx is not None, "missing wafflify.suspend import"
    rev_direct = defaultdict(set)
    for caller_idx, callees in info["direct"].items():
        for callee in callees:
            rev_direct[callee].add(caller_idx)
    callers_of_sig = defaultdict(set)
    for caller_idx, sigs in info["indirect"].items():
        for s in sigs:
            callers_of_sig[s].add(caller_idx)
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
    return closed

def fmt_closure(info, closed):
    names = info["names"]
    return sorted(f"{names.get(i, f'func_{i}')}#{i}" for i in closed)

# Check 1: ordinary binary
ord_info = inspect(f"{work_dir}/ordinary.wasm")
assert ord_info["t0_names"] == ["cmp_int"], f"unexpected ordinary table0: {ord_info['t0_names']}"
for fi, sigs in ord_info["indirect"].items():
    fn = ord_info["names"].get(fi, f"func_{fi}")
    assert sigs == {"(i32,i32)->(i32)"}, f"unexpected call_indirect in {fn}#{fi}: {sigs}"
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
ck_indirect_names = {ck_info["names"].get(fi, f"func_{fi}") for fi in ck_info["indirect"]}
for sym in ("__wasi_stdio_cookie_read", "__wasi_stdio_cookie_write",
            "__wasi_stdio_cookie_seek", "__wasi_stdio_cookie_close"):
    assert sym in ck_indirect_names, f"cookie strong override {sym} missing call_indirect"

# Check 4: continuation closure isolation & soundness (keyed by numeric function index)
fo_info = inspect(f"{work_dir}/fork-ordinary.wasm")
fo_closed = closure_from_suspend(fo_info)
fo_names = {fo_info["names"].get(i, f"func_{i}") for i in fo_closed}
for isolated in ("vfprintf", "fwrite", "fflush", "fclose", "__stdio_exit",
                 "__wasi_stdio_write", "__wasi_stdio_close", "qsort"):
    assert isolated not in fo_names, (
        f"ordinary closure leaked {isolated}: {fmt_closure(fo_info, fo_closed)}"
    )

fc_info = inspect(f"{work_dir}/fork-cookie.wasm")
fc_closed = closure_from_suspend(fc_info)
fc_names = {fc_info["names"].get(i, f"func_{i}") for i in fc_closed}
for required in ("cread", "__wasi_stdio_cookie_read", "__wasi_stdio_read", "fread"):
    assert required in fc_names, (
        f"cookie closure missed {required}: {fmt_closure(fc_info, fc_closed)}"
    )

# Isolate both qsort directions with both qsort and __qsort_r linked in the same binary.
fq2_info = inspect(f"{work_dir}/fork-qsort2.wasm")
fq2_closed = closure_from_suspend(fq2_info)
fq2_names = {fq2_info["names"].get(i, f"func_{i}") for i in fq2_closed}
for present in ("cmp2", "cmp3", "qsort", "__qsort_r"):
    assert present in fq2_info["all_names"], f"fork-qsort2 missing linked symbol {present}"
for required in ("cmp2", "qsort"):
    assert required in fq2_names, (
        f"fork-qsort2 closure missed {required}: {fmt_closure(fq2_info, fq2_closed)}"
    )
for isolated in ("cmp3", "__qsort_r", "qsort_r"):
    assert isolated not in fq2_names, (
        f"fork-qsort2 closure leaked {isolated}: {fmt_closure(fq2_info, fq2_closed)}"
    )
fq2_trinkles = [i for i, nm in fq2_info["names"].items() if nm == "trinkle"]
assert len(fq2_trinkles) == 2, f"fork-qsort2 expected 2 trinkle funcs, got {fq2_trinkles}"
fq2_closed_trinkles = [i for i in fq2_trinkles if i in fq2_closed]
assert len(fq2_closed_trinkles) == 1, (
    f"fork-qsort2 conflated trinkle funcs: {fq2_closed_trinkles} of {fq2_trinkles}"
)

fq3_info = inspect(f"{work_dir}/fork-qsort3.wasm")
fq3_closed = closure_from_suspend(fq3_info)
fq3_names = {fq3_info["names"].get(i, f"func_{i}") for i in fq3_closed}
for present in ("cmp2", "cmp3", "qsort", "__qsort_r"):
    assert present in fq3_info["all_names"], f"fork-qsort3 missing linked symbol {present}"
for required in ("cmp3", "__qsort_r"):
    assert required in fq3_names, (
        f"fork-qsort3 closure missed {required}: {fmt_closure(fq3_info, fq3_closed)}"
    )
for isolated in ("cmp2", "qsort"):
    assert isolated not in fq3_names, (
        f"fork-qsort3 closure leaked {isolated}: {fmt_closure(fq3_info, fq3_closed)}"
    )
fq3_trinkles = [i for i, nm in fq3_info["names"].items() if nm == "trinkle"]
assert len(fq3_trinkles) == 2, f"fork-qsort3 expected 2 trinkle funcs, got {fq3_trinkles}"
fq3_closed_trinkles = [i for i in fq3_trinkles if i in fq3_closed]
assert len(fq3_closed_trinkles) == 1, (
    f"fork-qsort3 conflated trinkle funcs: {fq3_closed_trinkles} of {fq3_trinkles}"
)
PY

  # 5. Runtime conformance checks under Wasmtime (explicit exit-status verification).
  "${cc[@]}" "$repo_root/scripts/stdio-dispatch.c" -o "$dir/stdio-dispatch.wasm"
  if [[ -z ${WASMTIME:-} ]]; then return; fi

  mkdir -p "$dir/run"
  run_stdio_case() {
    local mode=$1 expected_file="$dir/run/$1.expected" out="$dir/run/$1.out"
    shift
    printf "$@" > "$expected_file"
    if ! "${engine[@]}" --dir "$dir/run::." "$dir/stdio-dispatch.wasm" "$mode" > "$out"; then
      echo "FAIL: stdio-dispatch $mode exited non-zero" >&2
      cat "$out" >&2
      return 1
    fi
    diff -u "$expected_file" "$out"
  }
  run_stdio_case all 'all ok\n'
  run_stdio_case stdout-default 'line1\nline2\n'
  run_stdio_case stdout-setvbuf 'kept-lbf\n'
  run_stdio_case freopen-stdout ''

  # 6. Executable one-shot fork() callback tests against the stub runtime.
  local fork_engine=("${engine[@]}"
    --preload "runtime_proc=$dir/stub-runtime-proc.wasm"
    --preload "wafflify=$dir/stub-wafflify.wasm")
  local case_wasm
  for case_wasm in fork-cookie fork-qsort2 fork-qsort3; do
    if ! "${fork_engine[@]}" "$dir/$case_wasm.wasm"; then
      echo "FAIL: $case_wasm failed under Wasmtime ($target)" >&2
      return 1
    fi
  done
}

check_stdio_dispatch
