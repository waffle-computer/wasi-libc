#!/usr/bin/env bash
set -euo pipefail

# Smoke-compile and import-isolation proofs for a built Waffle sysroot.
# Usage: smoke-test-sysroot.sh SYSROOT_DIR [wasm32-wasip1|wasm32-wasip1-threads] [--shared-memory]

readonly sysroot=${1:?Usage: smoke-test-sysroot.sh SYSROOT_DIR [TARGET]}
readonly target=${2:-wasm32-wasip1}
readonly sdk=${WASI_SDK_PATH:-/work/cache/wasi-sdk-35.0-x86_64-linux}
readonly clang="$sdk/bin/clang"
readonly objdump="$sdk/bin/llvm-objdump"
readonly libdir="$sysroot/lib/$target"

if [[ -n "${WASI_LIBC_SCRATCH_ROOT:-}" ]]; then
  readonly scratch=$WASI_LIBC_SCRATCH_ROOT
elif [[ -d /work/tmp && -w /work/tmp ]]; then
  readonly scratch=/work/tmp
else
  readonly scratch=${TMPDIR:-/tmp}
fi

readonly work=$(mktemp -d "$scratch/waffle-sysroot-smoke-XXXXXX")
trap 'rm -rf -- "$work"' EXIT

inspect_wasm() {
  python3 - "$1" <<'PY'
import sys

data = open(sys.argv[1], "rb").read()
assert data[:8] == b"\x00asm\x01\x00\x00\x00", "invalid wasm header"
off = 8

def read_u32():
    global off
    val = 0
    shift = 0
    while True:
        b = data[off]
        off += 1
        val |= (b & 0x7F) << shift
        if not (b & 0x80):
            return val
        shift += 7

def read_str():
    global off
    n = read_u32()
    s = data[off:off + n].decode("utf-8")
    off += n
    return s

valtypes = {0x7F: "i32", 0x7E: "i64", 0x7D: "f32", 0x7C: "f64", 0x7B: "v128", 0x70: "funcref", 0x6F: "externref"}
types = []
func_types = []
imports = []
exports = []
func_names = {}
segments = []
tag_count = 0
while off < len(data):
    sec_id = data[off]
    off += 1
    sec_len = read_u32()
    sec_end = off + sec_len
    if sec_id == 0:
        cname = read_str()
        if cname == "linking":
            read_u32()  # version
            while off < sec_end:
                sub_id = data[off]; off += 1
                sub_len = read_u32()
                sub_end = off + sub_len
                if sub_id == 5:  # WASM_SEGMENT_INFO
                    for _ in range(read_u32()):
                        sname = read_str()
                        align_log2 = read_u32()
                        read_u32()  # flags
                        segments.append(f"{sname}:{1 << align_log2}")
                off = sub_end
        if cname == "name":
            while off < sec_end:
                sub_id = data[off]; off += 1
                sub_len = read_u32()
                sub_end = off + sub_len
                if sub_id == 1:
                    ncount = read_u32()
                    for _ in range(ncount):
                        fidx = read_u32()
                        fname = read_str()
                        func_names[fname] = fidx
                off = sub_end
    elif sec_id == 1:
        count = read_u32()
        for _ in range(count):
            form = data[off]; off += 1
            assert form == 0x60, f"unexpected type form {form:#x}"
            nparams = read_u32()
            params = [valtypes.get(data[off + i], hex(data[off + i])) for i in range(nparams)]
            off += nparams
            nresults = read_u32()
            results = [valtypes.get(data[off + i], hex(data[off + i])) for i in range(nresults)]
            off += nresults
            types.append(f"({','.join(params)})->({','.join(results)})")
    elif sec_id == 2:
        count = read_u32()
        for _ in range(count):
            mod = read_str()
            name = read_str()
            kind = data[off]
            off += 1
            sig = ""
            if kind == 0:
                tidx = read_u32()
                func_types.append(tidx)
                sig = ":" + types[tidx]
            elif kind == 1:
                off += 1
                flags = data[off]; off += 1
                read_u32()
                if flags & 1:
                    read_u32()
            elif kind == 2:
                flags = data[off]; off += 1
                if flags & 2:
                    print(f"SHARED={mod}.{name}")
                read_u32()
                if flags & 1:
                    read_u32()
            elif kind == 3:
                off += 2
            elif kind == 4:
                off += 1
                read_u32()
            imports.append(f"{mod}.{name}{sig}")
    elif sec_id == 3:
        count = read_u32()
        for _ in range(count):
            func_types.append(read_u32())
    elif sec_id == 7:
        count = read_u32()
        for _ in range(count):
            name = read_str()
            kind = data[off]
            off += 1
            idx = read_u32()
            sig = ":" + types[func_types[idx]] if kind == 0 else ""
            exports.append(f"{kind}:{name}{sig}")
    elif sec_id == 13:
        tag_count = read_u32()
    off = sec_end

print(f"TAGS={tag_count}")
for imp in imports:
    print(f"IMPORT={imp}")
for exp in exports:
    print(f"EXPORT={exp}")
for seg in segments:
    print(f"SEGMENT={seg}")
for fname, index in func_names.items():
    print(f"FUNC={fname}:{index}")
PY
}

# Fails with MESSAGE when WASM has an import that matches PATTERN. A failed inspection fails
# too, so call this as a plain statement: a condition would turn errexit off.
refuse_import() { # PATTERN WASM MESSAGE
  local info
  info=$(inspect_wasm "$2")
  if grep -E "$1" <<< "$info" >&2; then
    echo "FAIL: $3" >&2
    exit 1
  fi
}

readonly repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

if [[ ${3:-} == --shared-memory ]]; then
  : "${WASMTIME:?set WASMTIME to run the shared memory guests}"
  if [[ "$target" == *-threads ]]; then
    : "${WASMTIME_THREADS:?set WASMTIME_THREADS to run the mapping race}"
  fi
  source "$repo_root/scripts/shared-memory.sh"
  exit 0
fi

# grep -q exits at its first match. A command still writing to it then dies of SIGPIPE, and
# pipefail turns that match into a miss. Give grep -q a here-string or a file instead.
# The pattern also covers a pipe whose grep is on the next line.
if grep -lPz '(?<!\|)\|[\s\\]*grep( -[A-Za-z]+)* (-[A-Za-z]*q|--quiet)' "$repo_root"/scripts/*.sh; then
  echo "FAIL: a pipe into grep -q can miss a match under pipefail" >&2
  exit 1
fi

# errexit ignores a failed inspect_wasm in a here-string, a condition or a local declaration, and
# a check that expects no match then passes. Only a plain assignment stops the script.
if grep -nE 'inspect_wasm "\$' "$repo_root"/scripts/*.sh |
    grep -vE ':[[:digit:]]+: *[[:lower:][:digit:]_]+=\$\(inspect_wasm "[^"]+"\)$' >&2; then
  echo "FAIL: store inspect_wasm's output with a plain assignment first" >&2
  exit 1
fi

readonly modes_header="$repo_root/libc-bottom-half/headers/private/wasi/waffle_signal_modes.h"
rp_mode() {
  sed -n "s/^#define $1 \([0-9][0-9]*\)\$/\1/p" "$modes_header"
}

# With the process object the kernel resolves every path, so the program has no list of preopens.
check_kernel_paths() {
  local info=$1
  if grep -Eq '^(IMPORT=(runtime_fs\.cwd_route|runtime_proc\.cwd|wasi_snapshot_preview1\.fd_prestat_[a-z_]+)|FUNC=__wasilibc_populate_preopens):' <<< "$info"; then
    echo "FAIL: a program with the process object resolves paths in libc" >&2
    echo "$info" >&2
    exit 1
  fi
}

source "$repo_root/scripts/check-directory-flags.sh"
check_opendirat

# 1. Stock WASI guest: zero runtime_proc/runtime_fs/runtime_net imports, patched preopen scanner.
cat > "$work/stock.c" <<'EOF'
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
int main(void) {
  int fd = open("hello", O_RDONLY | O_CLOEXEC);
  if (fd >= 0) close(fd);
  puts("ok");
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--max-memory=268435456 "$work/stock.c" -o "$work/stock.wasm"
stock_info=$(inspect_wasm "$work/stock.wasm")
if printf '%s\n' "$stock_info" | grep -E '^IMPORT=runtime_(proc|fs|net)\.'; then
  echo "FAIL: stock WASI guest unexpectedly imported runtime_*" >&2
  exit 1
fi
if grep -q '^EXPORT=0:__waffle_signal_dispatch' <<< "$stock_info"; then
  echo "FAIL: stock WASI guest unexpectedly exported __waffle_signal_dispatch" >&2
  exit 1
fi
if ! "$objdump" --disassemble-symbols=__wasilibc_populate_preopens "$work/stock.wasm" | grep 'call' >/dev/null; then
  echo "FAIL: stock WASI guest missing __wasilibc_populate_preopens" >&2
  exit 1
fi
if ! grep -qx 'IMPORT=wasi_snapshot_preview1.fd_fdstat_get:(i32,i32)->(i32)' <<< "$stock_info"; then
  echo "FAIL: stock WASI guest missing wasi_snapshot_preview1.fd_fdstat_get import" >&2
  exit 1
fi

if grep -Eq '^FUNC=(getcwd|__wasilibc_absolutize):' <<< "$stock_info"; then
  echo "FAIL: stock open pulled in the cwd resolver" >&2
  exit 1
fi

# 2. The same guest with the process object leaves its paths to the kernel.
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--max-memory=268435456 "$work/stock.c" "$libdir/waffle-process.o" \
  -o "$work/profile.wasm"
profile_info=$(inspect_wasm "$work/profile.wasm")
# The process object selects the filesystem hooks. Open must install
# O_CLOEXEC in the same call, even for a read-only descriptor.
check_kernel_paths "$profile_info"
if [[ $(grep -Fc 'IMPORT=runtime_fs.path_open_mode:' <<< "$profile_info") != 1 ]] ||
   grep -Eq '^IMPORT=runtime_proc\.fd_(cloexec|dup):' <<< "$profile_info"; then
  echo "FAIL: open must install O_CLOEXEC in path_open_mode" >&2
  echo "$profile_info" >&2
  exit 1
fi

# The stock link reports the same principal through unistd.h and grp.h.
cat > "$work/principal.c" <<'EOF'
#include <assert.h>
#include <errno.h>
#include <grp.h>
#include <string.h>
#include <unistd.h>

int main(void) {
  gid_t groups[4] = {0};
  assert(getgroups(0, NULL) == 1);
  errno = 0;
  assert(getgroups(-1, groups) == -1 && errno == EINVAL);
  assert(groups[0] == 0);
  assert(getgroups(1, groups) == 1 && groups[0] == 1000);
  groups[0] = 0;
  assert(getgroups(4, groups) == 1 && groups[0] == 1000);
  assert(groups[1] == 0 && groups[2] == 0 && groups[3] == 0);
  assert(groups[0] == getgid() && groups[0] == getegid());

  const char *login = getlogin();
  assert(login && strcmp(login, "user") == 0);
  struct group *group = getgrgid(groups[0]);
  assert(group && strcmp(group->gr_name, login) == 0);
  char name[sizeof "user"];
  assert(getlogin_r(name, sizeof name - 1) == ERANGE);
  memset(name, '!', sizeof name);
  assert(getlogin_r(name, sizeof name) == 0);
  assert(memcmp(name, "user", sizeof name) == 0);

  assert(getuid() == 1000 && geteuid() == 1000);
  assert(setuid(1000) == 0 && seteuid(1000) == 0);
  assert(setgid(1000) == 0 && setegid(1000) == 0);
  uid_t bad_uids[] = {0, 1001, (uid_t)-1};
  for (unsigned i = 0; i < sizeof bad_uids / sizeof bad_uids[0]; i++) {
    errno = 0;
    assert(setuid(bad_uids[i]) == -1 && errno == EPERM);
    errno = 0;
    assert(seteuid(bad_uids[i]) == -1 && errno == EPERM);
  }
  gid_t bad_gids[] = {0, 1001, (gid_t)-1};
  for (unsigned i = 0; i < sizeof bad_gids / sizeof bad_gids[0]; i++) {
    errno = 0;
    assert(setgid(bad_gids[i]) == -1 && errno == EPERM);
    errno = 0;
    assert(setegid(bad_gids[i]) == -1 && errno == EPERM);
  }
  assert(setreuid(1000, 1000) == 0);
  assert(setreuid((uid_t)-1, 1000) == 0);
  assert(setreuid(1000, (uid_t)-1) == 0);
  assert(setreuid((uid_t)-1, (uid_t)-1) == 0);
  errno = 0;
  assert(setreuid(0, 1000) == -1 && errno == EPERM);
  errno = 0;
  assert(setreuid(1000, 0) == -1 && errno == EPERM);
  errno = 0;
  assert(setreuid(0, (uid_t)-1) == -1 && errno == EPERM);
  errno = 0;
  assert(setreuid((uid_t)-1, 1001) == -1 && errno == EPERM);
  assert(setregid(1000, 1000) == 0);
  assert(setregid((gid_t)-1, 1000) == 0);
  assert(setregid(1000, (gid_t)-1) == 0);
  assert(setregid((gid_t)-1, (gid_t)-1) == 0);
  errno = 0;
  assert(setregid(0, 1000) == -1 && errno == EPERM);
  errno = 0;
  assert(setregid(1000, 0) == -1 && errno == EPERM);
  errno = 0;
  assert(setregid(0, (gid_t)-1) == -1 && errno == EPERM);
  errno = 0;
  assert(setregid((gid_t)-1, 1001) == -1 && errno == EPERM);
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -Wl,--max-memory=268435456 "$work/principal.c" -o "$work/principal.wasm"
principal_info=$(inspect_wasm "$work/principal.wasm")
if grep -E '^IMPORT=runtime_(proc|fs|net)\.' <<< "$principal_info"; then
  echo "FAIL: principal credential setters unexpectedly imported runtime_*" >&2
  exit 1
fi

# System information. Compile the same calls with stock libc, the real command
# profile and recording hooks. The unused profile above must retain neither import.
cat > "$work/system-info.c" <<'EOF'
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

#ifdef RECORD_SYSTEM_INFO
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#include <wasi/waffle_posix.h>

static __wasi_errno_t failure;
static unsigned count_calls, release_calls;

__wasi_errno_t __waffle_nprocessors_hook(uint32_t *count) {
  count_calls++;
  if (!failure) *count = 19;
  return failure;
}

__wasi_errno_t __waffle_uname_release_hook(char *buf, uint32_t capacity) {
  release_calls++;
  assert(capacity == sizeof(((struct utsname *)0)->release));
  if (!failure) strcpy(buf, "6.12.0-probe");
  return failure;
}
#endif

static void check_info(long cpus, const char *release) {
  struct utsname name;
  assert(uname(&name) == 0);
  assert(strcmp(name.release, release) == 0);
  assert(strcmp(name.sysname, "Linux") == 0);
  assert(strcmp(name.nodename, "localhost") == 0);
  assert(strcmp(name.version, "#1 Waffle") == 0);
  char host[sizeof name.nodename];
  assert(gethostname(host, sizeof host) == 0 && strcmp(host, name.nodename) == 0);
  assert(strcmp(name.machine, "wasm32") == 0);
  assert(sysconf(_SC_NPROCESSORS_ONLN) == cpus);
  assert(sysconf(_SC_NPROCESSORS_CONF) == cpus);
}

int main(void) {
#ifdef RECORD_SYSTEM_INFO
  check_info(19, "6.12.0-probe");
  failure = EIO;
  struct utsname name;
  errno = 0;
  assert(uname(&name) == -1 && errno == EIO);
  errno = 0;
  assert(sysconf(_SC_NPROCESSORS_ONLN) == -1 && errno == EIO);
  errno = 0;
  assert(sysconf(_SC_NPROCESSORS_CONF) == -1 && errno == EIO);
  failure = ENOSYS;
#endif
  check_info(1, "0.0.0");
#ifdef RECORD_SYSTEM_INFO
  assert(count_calls == 6 && release_calls == 5);
#endif
  return 0;
}
EOF
system_cc=("$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror
  -Wl,--gc-sections -Wl,--max-memory=268435456 "$work/system-info.c")
"${system_cc[@]}" -o "$work/system-stock.wasm"
"${system_cc[@]}" "$libdir/waffle-process.o" -o "$work/system-profile.wasm"
"${system_cc[@]}" -DRECORD_SYSTEM_INFO -I"$repo_root/libc-bottom-half/headers/private" \
  -o "$work/system-hooks.wasm"
system_stock=$(inspect_wasm "$work/system-stock.wasm")
system_profile=$(inspect_wasm "$work/system-profile.wasm")
if grep -E '^IMPORT=runtime_' <<< "$system_stock"; then
  echo "FAIL: stock sysconf or uname imported a Waffle function" >&2
  exit 1
fi
for signature in 'nprocessors:(i32)->(i32)' 'uname_release:(i32,i32)->(i32)'; do
  if ! grep -Fxq "IMPORT=runtime_fs.$signature" <<< "$system_profile"; then
    echo "FAIL: command profile lacks runtime_fs.$signature" >&2
    exit 1
  fi
  if grep -Fq "IMPORT=runtime_fs.${signature%%:*}:" <<< "$profile_info"; then
    echo "FAIL: command profile retained unused runtime_fs.$signature" >&2
    exit 1
  fi
done
if [[ -n "${WASMTIME:-}" ]]; then
  system_flags=()
  if [[ "$target" == *-threads ]]; then
    system_flags+=(-W threads=y -W shared-memory=y)
  fi
  for guest in principal system-stock system-hooks; do
    "$WASMTIME" run "${system_flags[@]}" "$work/$guest.wasm"
  done
fi

# POSIX TZ offsets use the opposite sign from the local UTC offset.
cat > "$work/timezone.c" <<'EOF'
#include <stdlib.h>
#include <string.h>
#include <time.h>
int main(void) {
  time_t epoch = 0;
  struct tm local;
  if (setenv("TZ", "UTC-5:30", 1)) return 1;
  tzset();
  if (localtime_r(&epoch, &local) != &local) return 1;
  return local.tm_hour != 5 || local.tm_min != 30 || local.tm_isdst ||
         timezone != -19800 || daylight || strcmp(tzname[0], "UTC");
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -Wl,--max-memory=268435456 "$work/timezone.c" -o "$work/timezone.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  "$WASMTIME" run "${system_flags[@]}" "$work/timezone.wasm"
fi

# 2b. FIFOs. mkfifo, mkfifoat, mknod and mknodat's FIFO case call the profile's one FIFO hook over
#     runtime_fs.path_mkfifo. mknod of type 0 or S_IFREG creates an empty regular file through
#     openat, as on Linux; any other type fails before the hook (EPERM for a known type, EINVAL for
#     bits naming none). A stock link imports nothing and its FIFO calls fail with ENOSYS. The hook
#     guest links its own recording hook instead of waffle-process.o, so with WASMTIME set it
#     checks the dirfd, relative path and mode libc hands the host, and the errno it returns, for
#     absolute paths, a dirfd, and relative paths after chdir. The kernel-cwd guest links the
#     process object, so libc leaves every path to the kernel.
cat > "$work/fifo-types.h" <<'EOF'
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
static int fifo_failures;
static void expect_errno(const char *what, int ret, int want) {
  if (ret != -1 || errno != want) {
    printf("FAIL %s: ret %d errno %d, want -1 errno %d\n", what, ret, errno, want);
    fifo_failures++;
  }
}
#include <string.h>
#include <unistd.h>
static void expect_regular(const char *what, int ret, int dirfd, const char *name) {
  struct stat st;
  if (ret != 0 || fstatat(dirfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode) ||
      st.st_size != 0) {
    printf("FAIL %s: ret %d errno %d, want an empty regular file\n", what, ret, errno);
    fifo_failures++;
  }
}
// `dir` is the absolute spelling of `dirfd`, ending in '/'.
static inline void check_other_types(int dirfd, const char *dir) {
  static const mode_t eperm[] = {S_IFDIR, S_IFCHR, S_IFBLK, S_IFSOCK};
  char path[64];
  snprintf(path, sizeof path, "%sn", dir);
  for (unsigned i = 0; i < sizeof eperm / sizeof eperm[0]; i++) {
    errno = 0;
    expect_errno("mknod EPERM", mknod(path, eperm[i] | 0644, 0), EPERM);
    errno = 0;
    expect_errno("mknodat EPERM", mknodat(dirfd, "n", eperm[i] | 0644, 0), EPERM);
  }
  errno = 0;
  expect_errno("mknod S_IFLNK", mknod(path, S_IFLNK | 0644, 0), EINVAL);
  errno = 0;
  expect_errno("mknodat S_IFMT", mknodat(dirfd, "n", S_IFMT | 0644, 0), EINVAL);
  snprintf(path, sizeof path, "%sreg-a", dir);
  expect_regular("mknod S_IFREG", mknod(path, S_IFREG | 0644, 7), dirfd, "reg-a");
  errno = 0;
  expect_errno("mknod S_IFREG existing", mknod(path, S_IFREG | 0644, 0), EEXIST);
  expect_regular("mknodat type 0", mknodat(dirfd, "reg-b", 0600, 0), dirfd, "reg-b");
  errno = 0;
  expect_errno("mknodat type 0 existing", mknodat(dirfd, "reg-b", 0600, 0), EEXIST);
  unlinkat(dirfd, "reg-a", 0);
  unlinkat(dirfd, "reg-b", 0);
}
EOF
cat > "$work/fifo-stock.c" <<'EOF'
#include "fifo-types.h"
int main(void) {
  int dirfd = open("/fifo", O_RDONLY | O_DIRECTORY);
  if (dirfd < 0) {
    puts("FAIL open /fifo");
    return 1;
  }
  check_other_types(dirfd, "/fifo/");
  errno = 0;
  expect_errno("stock mkfifo", mkfifo("/fifo/a", 0644), ENOSYS);
  errno = 0;
  expect_errno("stock mkfifoat", mkfifoat(dirfd, "b", 0644), ENOSYS);
  errno = 0;
  expect_errno("stock mknod", mknod("/fifo/c", S_IFIFO | 0644, 0), ENOSYS);
  errno = 0;
  expect_errno("stock mknodat", mknodat(dirfd, "d", S_IFIFO | 0644, 0), ENOSYS);
  puts(fifo_failures ? "FAIL stock fifo" : "ok stock fifo");
  return fifo_failures != 0;
}
EOF
cat > "$work/fifo-hook.c" <<'EOF'
#include <string.h>
#include <unistd.h>
#include <wasi/api.h>
#include "fifo-types.h"
static int calls;
static __wasi_fd_t seen_fd;
static char seen_path[32];
static uint32_t seen_mode;
static __wasi_errno_t next_error;
__wasi_errno_t __waffle_path_mkfifo_hook(__wasi_fd_t fd, const char *path, uint32_t mode) {
  calls++;
  seen_fd = fd;
  strncpy(seen_path, path, sizeof seen_path - 1);
  seen_mode = mode;
  return next_error;
}
static void expect_call(const char *what, int ret, int fd, const char *path, uint32_t mode) {
  if (ret != 0 || calls != 1 || (int)seen_fd != fd || strcmp(seen_path, path) != 0 ||
      seen_mode != mode) {
    printf("FAIL %s: ret %d calls %d fd %u path %s mode %o\n", what, ret, calls,
           (unsigned)seen_fd, seen_path, (unsigned)seen_mode);
    fifo_failures++;
  }
  calls = 0;
}
int main(void) {
  int dirfd = open("/fifo", O_RDONLY | O_DIRECTORY);
  if (dirfd < 0) {
    puts("FAIL open /fifo");
    return 1;
  }
  int preopen = 3;
  check_other_types(dirfd, "/fifo/");
  if (calls != 0) {
    puts("FAIL mknod of a non-FIFO type reached the hook");
    return 1;
  }
  expect_call("mkfifo", mkfifo("/fifo/a", 017644), preopen, "a", 07644);
  expect_call("mkfifoat abs", mkfifoat(dirfd, "/fifo/b", 0600), preopen, "b", 0600);
  expect_call("mkfifoat", mkfifoat(dirfd, "c", 0640), dirfd, "c", 0640);
  expect_call("mknod", mknod("/fifo/d", S_IFIFO | 0644, 77), preopen, "d", 0644);
  expect_call("mknodat", mknodat(dirfd, "e", S_IFIFO | 0604, 77), dirfd, "e", 0604);
  next_error = __WASI_ERRNO_EXIST;
  errno = 0;
  expect_errno("mkfifo EEXIST", mkfifo("/fifo/a", 0644), EEXIST);
  errno = 0;
  expect_errno("mknodat EEXIST", mknodat(dirfd, "e", S_IFIFO | 0644, 0), EEXIST);
  calls = 0;
  next_error = 0;
  errno = 0;
  expect_errno("mkfifo without preopen", mkfifo("/elsewhere/x", 0644), ENOENT);
  if (calls != 0) {
    puts("FAIL mkfifo outside every preopen reached the hook");
    fifo_failures++;
  }
  calls = 0;
  if (chdir("/fifo") != 0) {
    puts("FAIL chdir /fifo");
    return 1;
  }
  expect_call("relative mkfifo", mkfifo("r", 0644), preopen, "r", 0644);
  expect_call("mkfifoat AT_FDCWD", mkfifoat(AT_FDCWD, "r2", 0600), preopen, "r2", 0600);
  expect_call("relative mknod", mknod("r3", S_IFIFO | 0640, 0), preopen, "r3", 0640);
  puts(fifo_failures ? "FAIL hooked fifo" : "ok hooked fifo");
  return fifo_failures != 0;
}
EOF
# The kernel gets absolute and relative paths as they are spelled, even
# without a preopen. Wasmtime itself cannot open a kernel AT_FDCWD path.
cat > "$work/fifo-kernel-cwd.c" <<'EOF'
#include <stdlib.h>
#include <string.h>
#include <wasi/api.h>
#include "fifo-types.h"
static int calls;
static __wasi_fd_t seen_fd;
static char seen_path[32];
static uint32_t seen_mode;
#include <wasi/waffle_posix.h>
__wasi_errno_t __wrap___waffle_path_mkfifo_hook(__wasi_fd_t fd, const char *path, uint32_t mode) {
  calls++;
  seen_fd = fd;
  strncpy(seen_path, path, sizeof seen_path - 1);
  seen_mode = mode;
  return 0;
}
static void expect_sentinel(const char *what, int ret, const char *path, uint32_t mode) {
  if (ret != 0 || calls != 1 || seen_fd != (__wasi_fd_t)AT_FDCWD || strcmp(seen_path, path) != 0 ||
      seen_mode != mode) {
    printf("FAIL %s: ret %d calls %d fd %#x path %s mode %o\n", what, ret, calls,
           (unsigned)seen_fd, seen_path, (unsigned)seen_mode);
    fifo_failures++;
  }
  calls = 0;
}
int main(void) {
  expect_errno("kernel-cwd non-FIFO", mknod("/dir", S_IFDIR, 0), EPERM);
  expect_sentinel("kernel-cwd absolute", mkfifo("/abs", 0644), "/abs", 0644);
  expect_sentinel("kernel-cwd absolute at", mkfifoat(999, "/abs", 0600), "/abs", 0600);
  expect_sentinel("kernel-cwd mkfifo", mkfifo("rel", 0644), "rel", 0644);
  expect_sentinel("kernel-cwd mkfifoat", mkfifoat(AT_FDCWD, "rel2", 0600), "rel2", 0600);
  expect_sentinel("kernel-cwd mknodat", mknodat(AT_FDCWD, "rel3", S_IFIFO | 04755, 0), "rel3",
                  04755);
  expect_sentinel("kernel-cwd mknod", mknod("rel4", S_IFIFO | 0640, 9), "rel4", 0640);
  errno = 0;
  expect_errno("kernel-cwd empty path", mkfifo("", 0644), ENOENT);
  if (calls != 0) {
    puts("FAIL an empty path reached the hook");
    fifo_failures++;
  }
  puts(fifo_failures ? "FAIL kernel-cwd fifo" : "ok kernel-cwd fifo");
  return fifo_failures != 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -I"$work" \
  -Wl,--gc-sections -Wl,--max-memory=268435456 "$work/fifo-stock.c" -o "$work/fifo-stock.wasm"
refuse_import '^IMPORT=runtime_(proc|fs|net)\.' "$work/fifo-stock.wasm" \
  "a stock guest calling mkfifo and mknod imported runtime_*"
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 "$work/fifo-stock.c" -I"$work" \
  "$libdir/waffle-process.o" -o "$work/fifo-profile.wasm"
fifo_info=$(inspect_wasm "$work/fifo-profile.wasm")
check_kernel_paths "$fifo_info"
if ! grep -Fxq 'IMPORT=runtime_fs.path_mkfifo:(i32,i32,i32,i32)->(i32)' <<< "$fifo_info"; then
  echo "FAIL: a profile guest calling mkfifo and mknod lacks runtime_fs.path_mkfifo:(i32,i32,i32,i32)->(i32)" >&2
  exit 1
fi
# --gc-sections drops the hook, and its import, from a profile guest that never creates a FIFO.
if grep -q '^IMPORT=runtime_fs\.path_mkfifo:' <<< "$profile_info"; then
  echo "FAIL: the profile guest imported runtime_fs.path_mkfifo without calling mkfifo" >&2
  exit 1
fi
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -I"$work" \
  -Wl,--gc-sections -Wl,--max-memory=268435456 "$work/fifo-hook.c" -o "$work/fifo-hook.wasm"
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -I"$work" \
  -Wl,--gc-sections -Wl,--max-memory=268435456 -I "$repo_root/libc-bottom-half/headers/private" \
  "$work/fifo-kernel-cwd.c" "$libdir/waffle-process.o" -Wl,--wrap=__waffle_path_mkfifo_hook \
  -o "$work/fifo-kernel-cwd.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  fifo_wasmtime=()
  if [[ "$target" == *-threads ]]; then
    fifo_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  mkdir "$work/fifo"
  for guest in fifo-stock fifo-hook; do
    if ! "$WASMTIME" run "${fifo_wasmtime[@]}" --dir "$work/fifo::/fifo" "$work/$guest.wasm" \
      > "$work/$guest.out" 2>&1; then
      echo "FAIL: the $guest guest failed under Wasmtime:" >&2
      cat "$work/$guest.out" >&2
      exit 1
    fi
  done
  if [[ -n "$(ls -A "$work/fifo")" ]]; then
    echo "FAIL: the FIFO guests created entries without a host hook" >&2
    exit 1
  fi
  if ! "$WASMTIME" run "${fifo_wasmtime[@]}" -W unknown-imports-trap=y "$work/fifo-kernel-cwd.wasm" \
    > "$work/fifo-kernel-cwd.out" 2>&1; then
    echo "FAIL: the fifo-kernel-cwd guest failed under Wasmtime:" >&2
    cat "$work/fifo-kernel-cwd.out" >&2
    exit 1
  fi
fi

# 2c. Empty pathnames fail with ENOENT unless fstatat requests AT_EMPTY_PATH.
#     Check both root and nested preopens, with and without chdir.
cat > "$work/empty-path.c" <<'EOF'
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
static int failures;
static void expect_enoent(const char *what, int ret) {
  if (ret != -1 || errno != ENOENT) {
    printf("FAIL %s(\"\"): ret %d errno %d, want -1 ENOENT\n", what, ret, errno);
    failures++;
  }
  errno = 0;
}
int main(void) {
  struct stat st;
  errno = 0;
#ifdef WITH_CHDIR
  // chdir brings in the cwd resolver even on a stock link.
  if (chdir("/sub") != 0 && chdir("/") != 0) {
    puts("FAIL chdir");
    return 1;
  }
  expect_enoent("chdir", chdir(""));
  struct stat cwd;
  if (stat(".", &cwd) || fstatat(AT_FDCWD, "", &st, AT_EMPTY_PATH) ||
      !S_ISDIR(st.st_mode) || st.st_dev != cwd.st_dev || st.st_ino != cwd.st_ino) {
    puts("FAIL AT_EMPTY_PATH on cwd");
    return 1;
  }
#endif
  expect_enoent("mkdir", mkdir("", 0755));
  expect_enoent("open", open("", O_RDONLY));
  expect_enoent("open O_CREAT", open("", O_WRONLY | O_CREAT, 0644));
  expect_enoent("stat", stat("", &st));
  expect_enoent("fstatat AT_FDCWD", fstatat(AT_FDCWD, "", &st, 0));
  expect_enoent("fstatat preopen", fstatat(3, "", &st, 0));
  if (fstatat(3, "", &st, AT_EMPTY_PATH) || !S_ISDIR(st.st_mode)) {
    puts("FAIL AT_EMPTY_PATH on preopen");
    return 1;
  }
  expect_enoent("lstat", lstat("", &st));
  expect_enoent("access", access("", F_OK));
  expect_enoent("unlink", unlink(""));
  expect_enoent("rmdir", rmdir(""));
  expect_enoent("rename from", rename("", "x"));
  expect_enoent("opendir", opendir("") == NULL ? -1 : 0);
  expect_enoent("openat AT_FDCWD", openat(AT_FDCWD, "", O_RDONLY));
  expect_enoent("mkdirat AT_FDCWD", mkdirat(AT_FDCWD, "", 0755));
  expect_enoent("mkfifo", mkfifo("", 0644));
  puts(failures ? "FAIL empty paths" : "ok empty paths");
  return failures != 0;
}
EOF
for variant in plain chdir; do
  variant_flags=()
  [[ "$variant" == chdir ]] && variant_flags=(-DWITH_CHDIR)
  "$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${variant_flags[@]}" \
    -Wl,--max-memory=268435456 "$work/empty-path.c" -o "$work/empty-path-$variant.wasm"
done
if [[ -n "${WASMTIME:-}" ]]; then
  empty_wasmtime=()
  if [[ "$target" == *-threads ]]; then
    empty_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  mkdir -p "$work/empty-root/sub"
  for variant in plain chdir; do
    for mount in / /sub; do
      if ! "$WASMTIME" run "${empty_wasmtime[@]}" --dir "$work/empty-root$mount::$mount" \
        "$work/empty-path-$variant.wasm" > "$work/empty-path.out" 2>&1; then
        echo "FAIL: the $variant empty-path guest failed under Wasmtime with a $mount preopen:" >&2
        cat "$work/empty-path.out" >&2
        exit 1
      fi
    done
  done
fi

# A direct call must select the allocating resolver without a chdir reference.
cat > "$work/relpath.c" <<'EOF'
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <wasi/libc-find-relpath.h>
int main(void) {
  const char *prefix;
  char *relative = NULL;
  size_t capacity = 0;
  if (__wasilibc_find_relpath_alloc("file", &prefix, &relative, &capacity, 1) < 0)
    return 1;
  if (*prefix || strcmp(relative, "file")) return 1;
  free(relative);
  char small[1];
  relative = small;
  return __wasilibc_find_relpath("file", &prefix, &relative, sizeof small) != -1 ||
         errno != ERANGE;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -Wl,--max-memory=268435456 "$work/relpath.c" -o "$work/relpath.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  "$WASMTIME" run "${empty_wasmtime[@]}" --dir "$work/empty-root::/" "$work/relpath.wasm"
fi

# 2d. The extended filestat names a FIFO. Preview 1 has no FIFO filetype, so the profile's stat
#     hooks set __WAFFLE_FILESTAT_EXT_FIFO and libc reports S_IFIFO whatever the filetype says.
#     Without the flag the filetype decides, as before. __WAFFLE_FILESTAT_EXT_RDEV carries a
#     character device's number, in musl's dev_t layout, into st_rdev; without the flag st_rdev
#     stays 0 whatever the rdev word holds. The guest links its own stat hooks instead of
#     waffle-process.o, so with WASMTIME set it runs against answers it chooses.
cat > "$work/stat-fifo.c" <<'EOF'
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <wasi/api.h>
// The layout of __waffle_filestat_ext_t in <wasi/waffle_posix.h>, a private header.
typedef struct {
  __wasi_filestat_t stat;
  uint32_t flags, mode, uid, gid;
  uint64_t blocks, rdev;
} ext_t;
_Static_assert(sizeof(ext_t) == 96, "the extended filestat is 96 bytes");
#define EXT_MODE 1u
#define EXT_FIFO 8u
#define EXT_RDEV 16u
// Raw Linux device numbers keep a matching encoder and decoder from hiding a layout error.
_Static_assert(makedev(136, 300) == 0x10882cULL, "high minor bits");
_Static_assert(makedev(4097, 1) == 0x100000000101ULL, "high major bits");
static void answer(const char *name, ext_t *out) {
  memset(out, 0, sizeof *out);
  out->stat.ino = 7;
  out->stat.nlink = 1;
  out->flags = EXT_MODE;
  out->mode = 0640;
  if (strcmp(name, "fifo") == 0) {
    out->stat.filetype = __WASI_FILETYPE_UNKNOWN;
    out->flags |= EXT_FIFO;
  } else if (strcmp(name, "fifo-regular") == 0) {
    out->stat.filetype = __WASI_FILETYPE_REGULAR_FILE;
    out->flags |= EXT_FIFO;
  } else if (strcmp(name, "socket") == 0) {
    out->stat.filetype = __WASI_FILETYPE_SOCKET_STREAM;
  } else if (strcmp(name, "pts") == 0) {
    out->stat.filetype = __WASI_FILETYPE_CHARACTER_DEVICE;
    out->flags |= EXT_RDEV;
    out->rdev = makedev(136, 300);
  } else if (strcmp(name, "wide") == 0) {
    // A major above 4095 sets bits 32 and up, which a 32-bit copy would lose.
    out->stat.filetype = __WASI_FILETYPE_CHARACTER_DEVICE;
    out->flags |= EXT_RDEV;
    out->rdev = makedev(4097, 1);
  } else if (strcmp(name, "char") == 0) {
    // A device number without the flag is not reported.
    out->stat.filetype = __WASI_FILETYPE_CHARACTER_DEVICE;
    out->rdev = makedev(1, 3);
  } else {
    out->stat.filetype = __WASI_FILETYPE_REGULAR_FILE;
  }
}
__wasi_errno_t __waffle_path_filestat_get_hook(__wasi_fd_t fd, __wasi_lookupflags_t flags,
                                               const char *path, ext_t *out) {
  (void)fd;
  (void)flags;
  answer(path, out);
  return 0;
}
__wasi_errno_t __waffle_fd_filestat_get_hook(__wasi_fd_t fd, ext_t *out) {
  (void)fd;
  answer("fifo", out);
  return 0;
}
static int failures;
static void expect_type(const char *what, int ret, const struct stat *st, mode_t type) {
  if (ret != 0 || (st->st_mode & S_IFMT) != type || (st->st_mode & 07777) != 0640) {
    printf("FAIL %s: ret %d mode 0%o, want type 0%o and 0640\n", what, ret,
           (unsigned)st->st_mode, (unsigned)type);
    failures++;
  }
}
int main(void) {
  struct stat st;
  expect_type("stat fifo", stat("/fifo", &st), &st, S_IFIFO);
  expect_type("lstat fifo", lstat("/fifo", &st), &st, S_IFIFO);
  expect_type("fstatat fifo", fstatat(3, "fifo", &st, AT_SYMLINK_NOFOLLOW), &st, S_IFIFO);
  expect_type("flag over filetype", stat("/fifo-regular", &st), &st, S_IFIFO);
  expect_type("socket", stat("/socket", &st), &st, S_IFSOCK);
  expect_type("regular", stat("/file", &st), &st, S_IFREG);
  expect_type("fstat", fstat(3, &st), &st, S_IFIFO);
  expect_type("rdev", stat("/pts", &st), &st, S_IFCHR);
  if (major(st.st_rdev) != 136 || minor(st.st_rdev) != 300) {
    printf("FAIL rdev: %u:%u, want 136:300\n", major(st.st_rdev), minor(st.st_rdev));
    failures++;
  }
  expect_type("wide rdev", stat("/wide", &st), &st, S_IFCHR);
  if (major(st.st_rdev) != 4097 || minor(st.st_rdev) != 1) {
    printf("FAIL wide rdev: %u:%u, want 4097:1\n", major(st.st_rdev), minor(st.st_rdev));
    failures++;
  }
  expect_type("no rdev", stat("/char", &st), &st, S_IFCHR);
  if (st.st_rdev != 0) {
    printf("FAIL no rdev: %llu, want 0\n", (unsigned long long)st.st_rdev);
    failures++;
  }
  puts(failures ? "FAIL stat fifo" : "ok stat fifo");
  return failures != 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -Wl,--gc-sections \
  -Wl,--max-memory=268435456 "$work/stat-fifo.c" -o "$work/stat-fifo.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  stat_wasmtime=()
  if [[ "$target" == *-threads ]]; then
    stat_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  mkdir -p "$work/stat-root"
  if ! "$WASMTIME" run "${stat_wasmtime[@]}" --dir "$work/stat-root::/" "$work/stat-fifo.wasm" \
    > "$work/stat-fifo.out" 2>&1; then
    echo "FAIL: the extended filestat FIFO guest failed under Wasmtime:" >&2
    cat "$work/stat-fifo.out" >&2
    exit 1
  fi
fi

# 2e. truncate by path. Under the profile, truncate sends the path to the host through
#     runtime_fs.path_truncate, so the host can refuse a FIFO with EINVAL without opening it, and
#     the host's errno is final. Only a link without the hook opens the file and calls ftruncate. A
#     negative length fails EINVAL before any lookup, as on Linux. The hook guest records what libc
#     hands the host; the kernel-cwd guest checks the AT_FDCWD sentinel for a relative path.
cat > "$work/truncate-common.h" <<'EOF'
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static int truncate_failures;
static void expect_errno(const char *what, int ret, int want) {
  if (ret != -1 || errno != want) {
    printf("FAIL %s: ret %d errno %d, want -1 errno %d\n", what, ret, errno, want);
    truncate_failures++;
  }
}
__attribute__((unused)) static void expect_size(const char *what, int ret, const char *path,
                                                off_t size) {
  struct stat st;
  if (ret != 0 || stat(path, &st) != 0 || st.st_size != size) {
    printf("FAIL %s: ret %d errno %d, want size %lld\n", what, ret, errno, (long long)size);
    truncate_failures++;
  }
}
__attribute__((unused)) static void make_file(const char *path) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0 || write(fd, "0123456789", 10) != 10 || close(fd) != 0) {
    printf("FAIL create %s\n", path);
    truncate_failures++;
  }
}
EOF
cat > "$work/truncate-stock.c" <<'EOF'
#include "truncate-common.h"
int main(void) {
  make_file("/trunc/a");
  expect_size("stock truncate", truncate("/trunc/a", 4), "/trunc/a", 4);
  expect_size("stock truncate grow", truncate("/trunc/a", 12), "/trunc/a", 12);
  errno = 0;
  expect_errno("stock truncate negative", truncate("/trunc/a", -1), EINVAL);
  errno = 0;
  expect_errno("stock truncate missing", truncate("/trunc/missing", 0), ENOENT);
  unlink("/trunc/a");
  puts(truncate_failures ? "FAIL stock truncate" : "ok stock truncate");
  return truncate_failures != 0;
}
EOF
cat > "$work/truncate-hook.c" <<'EOF'
#include <wasi/api.h>
#include "truncate-common.h"
static int calls;
static __wasi_fd_t seen_fd;
static char seen_path[32];
static __wasi_filesize_t seen_size;
static __wasi_errno_t next_error;
__wasi_errno_t __waffle_path_truncate_hook(__wasi_fd_t fd, const char *path,
                                           __wasi_filesize_t size) {
  calls++;
  seen_fd = fd;
  strncpy(seen_path, path, sizeof seen_path - 1);
  seen_size = size;
  return next_error;
}
static void expect_call(const char *what, int ret, int fd, const char *path,
                        __wasi_filesize_t size) {
  if (ret != 0 || calls != 1 || (int)seen_fd != fd || strcmp(seen_path, path) != 0 ||
      seen_size != size) {
    printf("FAIL %s: ret %d calls %d fd %u path %s size %llu\n", what, ret, calls,
           (unsigned)seen_fd, seen_path, (unsigned long long)seen_size);
    truncate_failures++;
  }
  calls = 0;
}
static void expect_no_call(const char *what) {
  if (calls != 0) {
    printf("FAIL %s reached the hook\n", what);
    truncate_failures++;
  }
  calls = 0;
}
int main(void) {
  int preopen = 3;
  make_file("/trunc/a");
  expect_call("truncate", truncate("/trunc/a", 5), preopen, "a", 5);
  expect_call("truncate large", truncate("/trunc/a", 0x100000000LL), preopen, "a", 0x100000000ULL);
  next_error = __WASI_ERRNO_INVAL;
  errno = 0;
  expect_errno("truncate host EINVAL", truncate("/trunc/a", 0), EINVAL);
  calls = 0;
  next_error = 0;
  errno = 0;
  expect_errno("truncate negative", truncate("/trunc/a", -1), EINVAL);
  expect_no_call("a negative length");
  errno = 0;
  expect_errno("truncate without preopen", truncate("/elsewhere/x", 0), ENOENT);
  expect_no_call("a path outside every preopen");
  // The host's answer is final: ENOSYS comes back as ENOSYS and the file is never opened.
  next_error = __WASI_ERRNO_NOSYS;
  errno = 0;
  expect_errno("truncate host ENOSYS", truncate("/trunc/a", 3), ENOSYS);
  calls = 0;
  next_error = 0;
  struct stat st;
  if (stat("/trunc/a", &st) != 0 || st.st_size != 10) {
    puts("FAIL truncate host ENOSYS changed the file");
    truncate_failures++;
  }
  if (chdir("/trunc") != 0) {
    puts("FAIL chdir /trunc");
    return 1;
  }
  expect_call("relative truncate", truncate("a", 7), preopen, "a", 7);
  unlink("/trunc/a");
  puts(truncate_failures ? "FAIL hooked truncate" : "ok hooked truncate");
  return truncate_failures != 0;
}
EOF
cat > "$work/truncate-kernel-cwd.c" <<'EOF'
#include <stdlib.h>
#include <wasi/api.h>
#include "truncate-common.h"
static int calls;
static __wasi_fd_t seen_fd;
static char seen_path[32];
static __wasi_filesize_t seen_size;
#include <wasi/waffle_posix.h>
__wasi_errno_t __wrap___waffle_path_truncate_hook(__wasi_fd_t fd, const char *path,
                                                  __wasi_filesize_t size) {
  calls++;
  seen_fd = fd;
  strncpy(seen_path, path, sizeof seen_path - 1);
  seen_size = size;
  return 0;
}
int main(void) {
  int ret = truncate("rel", 9);
  if (ret != 0 || calls != 1 || seen_fd != (__wasi_fd_t)AT_FDCWD || strcmp(seen_path, "rel") != 0 ||
      seen_size != 9) {
    printf("FAIL kernel-cwd truncate: ret %d calls %d fd %#x path %s size %llu\n", ret, calls,
           (unsigned)seen_fd, seen_path, (unsigned long long)seen_size);
    truncate_failures++;
  }
  calls = 0;
  errno = 0;
  expect_errno("kernel-cwd empty path", truncate("", 0), ENOENT);
  if (calls != 0) {
    puts("FAIL an empty path reached the hook");
    truncate_failures++;
  }
  puts(truncate_failures ? "FAIL kernel-cwd truncate" : "ok kernel-cwd truncate");
  return truncate_failures != 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -I"$work" \
  -Wl,--gc-sections -Wl,--max-memory=268435456 "$work/truncate-stock.c" \
  -o "$work/truncate-stock.wasm"
refuse_import '^IMPORT=runtime_(proc|fs|net)\.' "$work/truncate-stock.wasm" \
  "a stock guest calling truncate imported runtime_*"
"$clang" --target="$target" --sysroot="$sysroot" -O2 -I"$work" \
  -Wl,--gc-sections -Wl,--max-memory=268435456 "$work/truncate-stock.c" \
  "$libdir/waffle-process.o" -o "$work/truncate-profile.wasm"
truncate_info=$(inspect_wasm "$work/truncate-profile.wasm")
check_kernel_paths "$truncate_info"
if ! grep -Fxq 'IMPORT=runtime_fs.path_truncate:(i32,i32,i32,i64)->(i32)' <<< "$truncate_info"; then
  echo "FAIL: a profile guest calling truncate lacks runtime_fs.path_truncate:(i32,i32,i32,i64)->(i32)" >&2
  exit 1
fi
# --gc-sections drops the hook, and its import, from a profile guest that never truncates by path.
if grep -q '^IMPORT=runtime_fs\.path_truncate:' <<< "$profile_info"; then
  echo "FAIL: the profile guest imported runtime_fs.path_truncate without calling truncate" >&2
  exit 1
fi
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -I"$work" \
  -Wl,--gc-sections -Wl,--max-memory=268435456 "$work/truncate-hook.c" \
  -o "$work/truncate-hook.wasm"
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -I"$work" \
  -Wl,--gc-sections -Wl,--max-memory=268435456 -I "$repo_root/libc-bottom-half/headers/private" \
  "$work/truncate-kernel-cwd.c" "$libdir/waffle-process.o" -Wl,--wrap=__waffle_path_truncate_hook \
  -o "$work/truncate-kernel-cwd.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  truncate_wasmtime=()
  if [[ "$target" == *-threads ]]; then
    truncate_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  mkdir "$work/trunc"
  for guest in truncate-stock truncate-hook; do
    if ! "$WASMTIME" run "${truncate_wasmtime[@]}" --dir "$work/trunc::/trunc" \
      "$work/$guest.wasm" > "$work/$guest.out" 2>&1; then
      echo "FAIL: the $guest guest failed under Wasmtime:" >&2
      cat "$work/$guest.out" >&2
      exit 1
    fi
  done
  mkdir "$work/trunc-root"
  if ! "$WASMTIME" run "${truncate_wasmtime[@]}" -W unknown-imports-trap=y --dir "$work/trunc-root::/" \
    "$work/truncate-kernel-cwd.wasm" > "$work/truncate-kernel-cwd.out" 2>&1; then
    echo "FAIL: the truncate-kernel-cwd guest failed under Wasmtime:" >&2
    cat "$work/truncate-kernel-cwd.out" >&2
    exit 1
  fi
fi

# 2f. Write intent. Under the profile, an open for writing (O_WRONLY or O_RDWR) goes through the
#     path_open_mode hook with __WAFFLE_OFLAGS_WRITE, so the host can refuse a directory with
#     EISDIR in the same lookup, as Linux's may_open does. A read-only open without O_CREAT, O_CLOEXEC
#     or O_NOCTTY stays on plain Preview 1 path_open. The guest links its own recording hook, so with
#     WASMTIME set it checks the oflags, mode and errno libc hands the host and returns, and that a
#     hook's ENOSYS comes back as ENOSYS without a Preview 1 open.
cat > "$work/open-write.c" <<'EOF'
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <wasi/api.h>
static int failures;
static int calls;
static int flag_calls;
int __waffle_fd_cloexec(int fd, int mode) {
  (void)fd, (void)mode;
  flag_calls++;
  return 0;
}
static __wasi_fd_t seen_fd;
static char seen_path[32];
static __wasi_oflags_t seen_oflags;
static uint32_t seen_mode;
static __wasi_errno_t next_error = __WASI_ERRNO_ACCES;
__wasi_errno_t __waffle_path_open_hook(__wasi_fd_t fd, __wasi_lookupflags_t dirflags,
                                       const char *path, __wasi_oflags_t oflags,
                                       __wasi_rights_t base, __wasi_rights_t inheriting,
                                       __wasi_fdflags_t fdflags, uint32_t mode,
                                       __wasi_fd_t *opened) {
  (void)dirflags, (void)base, (void)inheriting, (void)fdflags;
  if (!next_error)
    *opened = 42;
  calls++;
  seen_fd = fd;
  strncpy(seen_path, path, sizeof seen_path - 1);
  seen_oflags = oflags;
  seen_mode = mode;
  return next_error;
}
// The hook refuses with EACCES unless told otherwise, so each call shows up as -1 EACCES.
static void expect_hook(const char *what, int ret, const char *path, __wasi_oflags_t oflags,
                        uint32_t mode, int want_errno) {
  if (ret != -1 || errno != want_errno || calls != 1 || seen_fd != 3 ||
      strcmp(seen_path, path) != 0 || seen_oflags != oflags || seen_mode != mode) {
    printf("FAIL %s: ret %d errno %d calls %d fd %u path %s oflags %#x mode %o\n", what, ret,
           errno, calls, (unsigned)seen_fd, seen_path, (unsigned)seen_oflags,
           (unsigned)seen_mode);
    failures++;
  }
  calls = 0;
  errno = 0;
}
static void expect_plain(const char *what, int ret) {
  if (ret < 0 || calls != 0) {
    printf("FAIL %s: ret %d errno %d calls %d, want a Preview 1 open\n", what, ret, errno,
           calls);
    failures++;
  }
  if (ret >= 0)
    close(ret);
  calls = 0;
}
int main(void) {
  const __wasi_oflags_t write = 32, noctty = 16, cloexec = 64;
  next_error = __WASI_ERRNO_ISDIR;
  expect_hook("O_WRONLY dir", open("/w/dir", O_WRONLY), "dir", write, 0, EISDIR);
  expect_hook("O_RDWR dir", open("/w/dir", O_RDWR | O_DIRECTORY), "dir",
              write | __WASI_OFLAGS_DIRECTORY, 0, EISDIR);
  next_error = __WASI_ERRNO_ACCES;
  expect_hook("O_RDWR", open("/w/f", O_RDWR), "f", write, 0, EACCES);
  expect_hook("O_WRONLY O_CREAT O_TRUNC", open("/w/f", O_WRONLY | O_CREAT | O_TRUNC, 0640), "f",
              write | __WASI_OFLAGS_CREAT | __WASI_OFLAGS_TRUNC, 0640, EACCES);
  expect_hook("O_RDONLY O_CREAT", open("/w/f", O_RDONLY | O_CREAT, 0600), "f",
              __WASI_OFLAGS_CREAT, 0600, EACCES);
  expect_hook("O_WRONLY O_NOCTTY", open("/w/f", O_WRONLY | O_NOCTTY), "f", write | noctty, 0,
              EACCES);
  expect_hook("read cloexec", open("/w/f", O_RDONLY | O_CLOEXEC), "f", cloexec, 0, EACCES);
  expect_hook("opendir cloexec", opendir("/w/dir") == NULL ? -1 : 0, "dir",
              __WASI_OFLAGS_DIRECTORY | cloexec, 0, EACCES);
  expect_hook("create cloexec", open("/w/f", O_WRONLY | O_CREAT | O_NOCTTY | O_CLOEXEC, 0640),
              "f", write | __WASI_OFLAGS_CREAT | noctty | cloexec, 0640, EACCES);
  next_error = 0;
  if (open("/w/f", O_RDONLY | O_CLOEXEC) != 42 || calls != 1 ||
      seen_oflags != cloexec || flag_calls != 0)
    failures++;
  calls = 0;
  expect_plain("O_RDONLY", open("/w/f", O_RDONLY));
  expect_plain("O_RDONLY O_DIRECTORY", open("/w/dir", O_RDONLY | O_DIRECTORY));
  // The host's answer is final: ENOSYS comes back as ENOSYS, and the name is never opened, so a
  // creating open leaves nothing behind.
  next_error = __WASI_ERRNO_NOSYS;
  expect_hook("cloexec ENOSYS", open("/w/f", O_RDONLY | O_CLOEXEC), "f", cloexec, 0,
              ENOSYS);
  expect_hook("host ENOSYS", open("/w/new", O_WRONLY | O_CREAT | O_EXCL, 0600), "new",
              write | __WASI_OFLAGS_CREAT | __WASI_OFLAGS_EXCL, 0600, ENOSYS);
  if (access("/w/new", F_OK) == 0 || errno != ENOENT) {
    printf("FAIL host ENOSYS opened the path: errno %d\n", errno);
    failures++;
  }
  puts(failures ? "FAIL open write intent" : "ok open write intent");
  return failures != 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -Wl,--gc-sections -Wl,--max-memory=268435456 "$work/open-write.c" -o "$work/open-write.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  write_wasmtime=()
  if [[ "$target" == *-threads ]]; then
    write_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  mkdir -p "$work/w/dir"
  : > "$work/w/f"
  if ! "$WASMTIME" run "${write_wasmtime[@]}" --dir "$work/w::/w" "$work/open-write.wasm" \
    > "$work/open-write.out" 2>&1; then
    echo "FAIL: the open-write guest failed under Wasmtime:" >&2
    cat "$work/open-write.out" >&2
    exit 1
  fi
fi

# 2g. readdir's d_type. Preview 1 has no FIFO filetype and its SOCKET_STREAM has DT_FIFO's value,
#     so readdir reports a socket filetype as DT_SOCK and stats an entry whose type is unknown,
#     as a FIFO's is, taking the type from the extended filestat. An entry with a known type is
#     never stated. The type is advisory: when the stat fails, even with ENOENT for an entry
#     removed since it was listed, the entry still comes back, as DT_UNKNOWN, and errno is
#     unchanged. The guest links its own stat hook, so with WASMTIME set it reads a directory with
#     real FIFOs and a socket, which Wasmtime lists as unknown, against answers it chooses.
cat > "$work/readdir-type.c" <<'EOF'
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <wasi/api.h>
#include <wasi/waffle_posix.h>
static int stated;
__wasi_errno_t __waffle_path_filestat_get_hook(__wasi_fd_t fd, __wasi_lookupflags_t flags,
                                               const char *path, __waffle_filestat_ext_t *out) {
  (void)fd;
  (void)flags;
  stated++;
  if (strcmp(path, "gone") == 0) return __WASI_ERRNO_NOENT;
  if (strcmp(path, "denied") == 0) return __WASI_ERRNO_ACCES;
  memset(out, 0, sizeof *out);
  out->stat.ino = 9;
  out->stat.nlink = 1;
  out->flags = __WAFFLE_FILESTAT_EXT_MODE;
  out->mode = 0640;
  if (strcmp(path, "fifo") == 0) {
    out->stat.filetype = __WASI_FILETYPE_UNKNOWN;
    out->flags |= __WAFFLE_FILESTAT_EXT_FIFO;
  } else if (strcmp(path, "sock") == 0) {
    out->stat.filetype = __WASI_FILETYPE_SOCKET_STREAM;
  } else {
    out->stat.filetype = __WASI_FILETYPE_REGULAR_FILE;
  }
  return 0;
}
static const char *const names[] = {"fifo", "sock", "file", "gone", "denied"};
static const int want[] = {DT_FIFO, DT_SOCK, DT_REG, DT_UNKNOWN, DT_UNKNOWN};
#define NAMES (sizeof names / sizeof names[0])
int main(void) {
  int got[NAMES] = {-1, -1, -1, -1, -1};
  int failures = 0;
  DIR *dir = opendir("/");
  if (dir == NULL) {
    puts("FAIL opendir");
    return 1;
  }
  for (;;) {
    // A failed type probe must leave errno as it was, on every entry and at the end.
    errno = 0;
    struct dirent *entry = readdir(dir);
    if (errno != 0) {
      printf("FAIL readdir set errno %d after %s\n", errno, entry ? entry->d_name : "the end");
      failures++;
    }
    if (entry == NULL) break;
    for (size_t i = 0; i < NAMES; i++)
      if (strcmp(entry->d_name, names[i]) == 0) got[i] = entry->d_type;
  }
  closedir(dir);
  for (size_t i = 0; i < NAMES; i++) {
    if (got[i] == want[i]) continue;
    printf("FAIL d_type %s %d, want %d\n", names[i], got[i], want[i]);
    failures++;
  }
  if (stated != 4) {
    printf("FAIL readdir stated %d entries, want the 4 of unknown type\n", stated);
    failures++;
  }
  puts(failures ? "FAIL readdir type" : "ok readdir type");
  return failures != 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -Wl,--gc-sections \
  -I "$repo_root/libc-bottom-half/headers/private" \
  -Wl,--max-memory=268435456 "$work/readdir-type.c" -o "$work/readdir-type.wasm"
# Without the process profile, opendir must still work through Preview 1 alone.
refuse_import '^IMPORT=runtime_' "$work/readdir-type.wasm" \
  "stock opendir imported a Waffle function"
if [[ -n "${WASMTIME:-}" ]]; then
  readdir_wasmtime=()
  if [[ "$target" == *-threads ]]; then
    readdir_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  readdir_root="$work/readdir-root"
  mkdir -p "$readdir_root"
  mkfifo "$readdir_root/fifo" "$readdir_root/gone" "$readdir_root/denied"
  : > "$readdir_root/file"
  (cd "$readdir_root" && python3 -c 'import socket; socket.socket(socket.AF_UNIX).bind("sock")')
  if ! "$WASMTIME" run "${readdir_wasmtime[@]}" --dir "$readdir_root::/" "$work/readdir-type.wasm" \
    > "$work/readdir-type.out" 2>&1; then
    echo "FAIL: the readdir d_type guest failed under Wasmtime:" >&2
    cat "$work/readdir-type.out" >&2
    exit 1
  fi
fi

# 2h. poll and select read Waffle's poll state. Waffle marks each fd event with
#     __WAFFLE_EVENTRWFLAGS_REVENTS and the descriptor's state as Linux's poll computes it, and
#     poll reports that state masked to the requested events, keeping POLLOUT beside POLLHUP.
#     select counts a hangup or an error as readable and an error as writable, for the sets it
#     was asked about, as Linux's select does, on every host. In poll, an unmarked event, a
#     stock host's, keeps Preview 1's mapping. The guest wraps the poll_oneoff import to answer
#     with the events it chooses, so it runs under any Preview 1 host.
cat > "$work/poll-revents.c" <<'EOF'
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <sys/select.h>
#include <wasi/api.h>
#include <wasi/waffle_posix.h>
#define REVENTS __WAFFLE_EVENTRWFLAGS_REVENTS
#define IN __WAFFLE_EVENTRWFLAGS_IN
#define OUT __WAFFLE_EVENTRWFLAGS_OUT
#define ERR __WAFFLE_EVENTRWFLAGS_ERR
#define HUP __WAFFLE_EVENTRWFLAGS_HUP
#define NVAL __WAFFLE_EVENTRWFLAGS_NVAL
#define HANGUP __WASI_EVENTRWFLAGS_FD_READWRITE_HANGUP
// The answer for each fd subscription: its flags, and its errno.
static __wasi_eventrwflags_t read_flags, write_flags;
static __wasi_errno_t answer_error;
__wasi_errno_t __wrap___imported_wasi_snapshot_preview1_poll_oneoff(
    const __wasi_subscription_t *in, __wasi_event_t *out, __wasi_size_t count,
    __wasi_size_t *ready) {
  __wasi_size_t n = 0;
  for (__wasi_size_t i = 0; i < count; i++) {
    __wasi_eventtype_t type = in[i].u.tag;
    if (type == __WASI_EVENTTYPE_CLOCK) continue;
    __wasi_eventrwflags_t flags = type == __WASI_EVENTTYPE_FD_READ ? read_flags : write_flags;
    if (flags == 0 && answer_error == 0) continue;
    out[n] = (__wasi_event_t){.userdata = in[i].userdata, .error = answer_error, .type = type};
    out[n].fd_readwrite.flags = flags;
    n++;
  }
  *ready = n;
  return 0;
}
static int failures;
static void expect_poll(const char *label, short events, __wasi_eventrwflags_t read,
                        __wasi_eventrwflags_t write, short want) {
  read_flags = read;
  write_flags = write;
  struct pollfd entry = {.fd = 0, .events = events};
  int got = poll(&entry, 1, 0);
  if (got == (want != 0) && entry.revents == want) return;
  printf("FAIL poll %s: %d revents 0x%x, want 0x%x\n", label, got, entry.revents, want);
  failures++;
}
// select on fd 0 in the read set when `reading` and the write set when `writing`; `want` names
// the sets that come back, 1 for read and 2 for write, or -1 for a failure with EBADF.
static void expect_select(const char *label, int reading, int writing,
                          __wasi_eventrwflags_t read, __wasi_eventrwflags_t write, int want) {
  read_flags = read;
  write_flags = write;
  fd_set readfds, writefds;
  FD_ZERO(&readfds);
  FD_ZERO(&writefds);
  if (reading) FD_SET(0, &readfds);
  if (writing) FD_SET(0, &writefds);
  struct timeval zero = {0, 0};
  errno = 0;
  int got = select(1, &readfds, &writefds, NULL, &zero);
  if (got < 0) got = errno == EBADF ? -1 : -2;
  if (got >= 0) got = (FD_ISSET(0, &readfds) ? 1 : 0) | (FD_ISSET(0, &writefds) ? 2 : 0);
  if (got == want) return;
  printf("FAIL select %s: %d, want %d\n", label, got, want);
  failures++;
}
int main(void) {
  // A drained pipe, or a pseudoterminal master whose slave left: POLLHUP alone.
  expect_poll("drained", POLLIN, REVENTS | HUP | HANGUP, 0, POLLHUP);
  expect_poll("bytes left", POLLIN, REVENTS | IN | HUP | HANGUP, 0, POLLIN | POLLHUP);
  // A master whose slave left stays writable.
  expect_poll("writable hangup", POLLIN | POLLOUT, REVENTS | HUP, REVENTS | OUT | HUP,
              POLLOUT | POLLHUP);
  // A slave whose master left: the state names all four, and poll masks the unrequested ones.
  expect_poll("hung-up read", POLLIN, REVENTS | IN | OUT | ERR | HUP, 0, POLLIN | POLLERR | POLLHUP);
  expect_poll("hung-up write", POLLOUT, 0, REVENTS | IN | OUT | ERR | HUP,
              POLLOUT | POLLERR | POLLHUP);
  // A pipe's write end with no reader left.
  expect_poll("no reader", POLLOUT, 0, REVENTS | OUT | ERR, POLLOUT | POLLERR);
  // A marked event carries its own state, whatever the errno says.
  answer_error = __WASI_ERRNO_BADF;
  expect_poll("closed", POLLIN, REVENTS | NVAL, 0, POLLNVAL);
  expect_select("closed", 1, 0, REVENTS | NVAL, 0, -1);
  answer_error = 0;
  // An unmarked event keeps Preview 1's mapping: a hangup is readable and ends writability,
  // EBADF is POLLNVAL, EPIPE is POLLHUP and any other errno is POLLERR.
  expect_poll("stock read", POLLIN, HANGUP, 0, POLLIN | POLLHUP);
  expect_poll("stock write", POLLOUT, 0, HANGUP, POLLHUP);
  answer_error = __WASI_ERRNO_BADF;
  expect_poll("stock closed", POLLIN, 0, 0, POLLNVAL);
  expect_select("stock closed", 1, 0, 0, 0, -1);
  answer_error = __WASI_ERRNO_PIPE;
  expect_poll("stock broken pipe", POLLOUT, 0, 0, POLLHUP);
  answer_error = __WASI_ERRNO_IO;
  expect_poll("stock error", POLLIN, 0, 0, POLLERR);
  // select counts an error as readable and writable on every host.
  expect_select("stock error", 1, 1, 0, 0, 3);
  answer_error = 0;
  expect_select("drained", 1, 0, REVENTS | HUP, 0, 1);
  expect_select("error", 1, 1, REVENTS | ERR, REVENTS | OUT | ERR, 3);
  // A hangup is readable only for a descriptor asked about for reading.
  expect_select("write set", 0, 1, 0, REVENTS | HUP, 0);
  puts(failures ? "FAIL poll revents" : "ok poll revents");
  return failures != 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -Wl,--gc-sections \
  -I "$repo_root/libc-bottom-half/headers/private" \
  -Wl,--wrap=__imported_wasi_snapshot_preview1_poll_oneoff \
  -Wl,--max-memory=268435456 "$work/poll-revents.c" -o "$work/poll-revents.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  poll_wasmtime=()
  if [[ "$target" == *-threads ]]; then
    poll_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  if ! "$WASMTIME" run "${poll_wasmtime[@]}" "$work/poll-revents.wasm" \
    > "$work/poll-revents.out" 2>&1; then
    echo "FAIL: the poll revents guest failed under Wasmtime:" >&2
    cat "$work/poll-revents.out" >&2
    exit 1
  fi
fi

# 2i. An empty writev never reaches fd_write. Preview 1's fd_write carries both write and writev,
#     and on a socket whose sends are shut an empty write fails EPIPE and raises SIGPIPE, as on
#     Linux, while Linux's writev returns 0 for no bytes. So writev with no bytes asks
#     fd_fdstat_get instead: it fails EBADF for a directory or a descriptor without the write
#     right, passes on the errno for one that is not open, and returns 0 otherwise. write of no
#     bytes and a writev with any bytes still call fd_write, and more than IOV_MAX iovecs fail
#     EINVAL first, as on Linux. A host's ENOTCAPABLE comes back as Linux's errno: EBADF from
#     writev, and from pwrite and pwritev ESPIPE for a descriptor that cannot seek, which Linux
#     checks first, or EBADF for one that cannot write. The guest wraps
#     fd_write, fd_pwrite and fd_fdstat_get for one scripted descriptor, so it runs under any
#     Preview 1 host.
cat > "$work/writev-empty.c" <<'EOF'
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <sys/uio.h>
#include <unistd.h>
#include <wasi/api.h>
#define FD 7
// The scripted descriptor: its fdstat answer, and the errno fd_write returns for it.
static __wasi_errno_t stat_error, write_error;
static __wasi_filetype_t filetype;
static __wasi_rights_t rights;
static int writes;
// fd_write and fd_pwrite are the imports, which write and pwrite call directly.
__wasi_errno_t __real___imported_wasi_snapshot_preview1_fd_write(
    __wasi_fd_t, const __wasi_ciovec_t *, size_t, __wasi_size_t *);
__wasi_errno_t __real___imported_wasi_snapshot_preview1_fd_pwrite(
    __wasi_fd_t, const __wasi_ciovec_t *, size_t, __wasi_filesize_t, __wasi_size_t *);
__wasi_errno_t __real___wasi_fd_fdstat_get(__wasi_fd_t, __wasi_fdstat_t *);
__wasi_errno_t __wrap___imported_wasi_snapshot_preview1_fd_write(
    __wasi_fd_t fd, const __wasi_ciovec_t *iovs, size_t count, __wasi_size_t *written) {
  if (fd != FD) return __real___imported_wasi_snapshot_preview1_fd_write(fd, iovs, count, written);
  writes++;
  *written = 0;
  for (size_t i = 0; i < count; i++) *written += iovs[i].buf_len;
  return write_error;
}
__wasi_errno_t __wrap___imported_wasi_snapshot_preview1_fd_pwrite(
    __wasi_fd_t fd, const __wasi_ciovec_t *iovs, size_t count, __wasi_filesize_t offset,
    __wasi_size_t *written) {
  if (fd != FD)
    return __real___imported_wasi_snapshot_preview1_fd_pwrite(fd, iovs, count, offset, written);
  return __wrap___imported_wasi_snapshot_preview1_fd_write(fd, iovs, count, written);
}
__wasi_errno_t __wrap___wasi_fd_fdstat_get(__wasi_fd_t fd, __wasi_fdstat_t *stat) {
  if (fd != FD) return __real___wasi_fd_fdstat_get(fd, stat);
  *stat = (__wasi_fdstat_t){.fs_filetype = filetype, .fs_rights_base = rights};
  return stat_error;
}
static int failures;
// `result` is the call's return and `want` the expected one; a failure must set `want_errno`.
// The call must have made `want_writes` fd_write calls.
static void expect(const char *label, ssize_t result, ssize_t want, int want_errno,
                   int want_writes) {
  int error = errno;
  int made = writes;
  writes = 0;
  if (result == want && (want >= 0 || error == want_errno) && made == want_writes) return;
  printf("FAIL %s: %zd errno %d after %d fd_write, want %zd errno %d after %d\n", label, result,
         error, made, want, want_errno, want_writes);
  failures++;
}
static void script(__wasi_errno_t stat, __wasi_filetype_t type, __wasi_rights_t base,
                   __wasi_errno_t write) {
  stat_error = stat;
  filetype = type;
  rights = base;
  write_error = write;
}
// Every empty writev shape answers `want` and `want_errno` without calling fd_write.
static void expect_empty(const char *label, ssize_t want, int want_errno) {
  struct iovec one = {"", 0};
  struct iovec two[2] = {{"", 0}, {"", 0}};
  errno = 0;
  expect(label, writev(FD, &one, 1), want, want_errno, 0);
  errno = 0;
  expect(label, writev(FD, two, 2), want, want_errno, 0);
  errno = 0;
  expect(label, writev(FD, NULL, 0), want, want_errno, 0);
}
int main(void) {
  struct iovec some[2] = {{"", 0}, {"x", 1}};
  // A socket whose sends are shut: fd_write fails EPIPE.
  script(0, __WASI_FILETYPE_SOCKET_STREAM, __WASI_RIGHTS_FD_WRITE, __WASI_ERRNO_PIPE);
  expect_empty("shut socket", 0, 0);
  errno = 0;
  expect("shut socket write", write(FD, "", 0), -1, EPIPE, 1);
  errno = 0;
  expect("shut socket writev", writev(FD, some, 2), -1, EPIPE, 1);
  // A writable file takes no bytes; bytes still go to fd_write.
  script(0, __WASI_FILETYPE_REGULAR_FILE, __WASI_RIGHTS_FD_WRITE, 0);
  expect_empty("file", 0, 0);
  expect("file writev", writev(FD, some, 2), 1, 0, 1);
  // Linux checks that the descriptor is open for writing before it sees an empty iovec.
  script(0, __WASI_FILETYPE_REGULAR_FILE, __WASI_RIGHTS_FD_READ, 0);
  expect_empty("read-only", -1, EBADF);
  script(0, __WASI_FILETYPE_DIRECTORY, __WASI_RIGHTS_FD_WRITE, 0);
  expect_empty("directory", -1, EBADF);
  // The rights would allow the write: only fdstat's errno says the descriptor is not open.
  script(__WASI_ERRNO_BADF, __WASI_FILETYPE_REGULAR_FILE, __WASI_RIGHTS_FD_WRITE, 0);
  expect_empty("closed", -1, EBADF);
  errno = 0;
  expect("negative count", writev(FD, NULL, -1), -1, EINVAL, 0);
  // Linux refuses more than IOV_MAX iovecs, empty or not, and takes exactly IOV_MAX.
  static struct iovec many[IOV_MAX + 1];
  for (int i = 0; i <= IOV_MAX; i++) many[i] = (struct iovec){"", 0};
  script(0, __WASI_FILETYPE_REGULAR_FILE, __WASI_RIGHTS_FD_WRITE, 0);
  errno = 0;
  expect("IOV_MAX empty", writev(FD, many, IOV_MAX), 0, 0, 0);
  errno = 0;
  expect("over IOV_MAX empty", writev(FD, many, IOV_MAX + 1), -1, EINVAL, 0);
  many[0] = (struct iovec){"x", 1};
  errno = 0;
  expect("over IOV_MAX", writev(FD, many, IOV_MAX + 1), -1, EINVAL, 0);
  // A host refuses a call the descriptor's rights do not allow with ENOTCAPABLE; libc reports
  // Linux's errno. A read-only file can seek but not write; a pipe's read end can do neither.
  script(0, __WASI_FILETYPE_REGULAR_FILE, __WASI_RIGHTS_FD_READ | __WASI_RIGHTS_FD_SEEK,
         __WASI_ERRNO_NOTCAPABLE);
  errno = 0;
  expect("read-only writev", writev(FD, some, 2), -1, EBADF, 1);
  errno = 0;
  expect("read-only pwritev", pwritev(FD, some, 2, 0), -1, EBADF, 1);
  errno = 0;
  expect("read-only pwrite", pwrite(FD, "x", 1, 0), -1, EBADF, 1);
  script(0, __WASI_FILETYPE_UNKNOWN, __WASI_RIGHTS_FD_WRITE, __WASI_ERRNO_NOTCAPABLE);
  errno = 0;
  expect("pipe pwritev", pwritev(FD, some, 2, 0), -1, ESPIPE, 1);
  errno = 0;
  expect("pipe pwrite", pwrite(FD, "x", 1, 0), -1, ESPIPE, 1);
  script(0, __WASI_FILETYPE_UNKNOWN, __WASI_RIGHTS_FD_READ, __WASI_ERRNO_NOTCAPABLE);
  errno = 0;
  expect("pipe read end pwritev", pwritev(FD, some, 2, 0), -1, ESPIPE, 1);
  errno = 0;
  expect("pipe read end pwrite", pwrite(FD, "x", 1, 0), -1, ESPIPE, 1);
  // Any other errno passes through, and a writable file takes the bytes.
  script(0, __WASI_FILETYPE_REGULAR_FILE, __WASI_RIGHTS_FD_WRITE | __WASI_RIGHTS_FD_SEEK,
         __WASI_ERRNO_IO);
  errno = 0;
  expect("pwritev error", pwritev(FD, some, 2, 0), -1, EIO, 1);
  script(0, __WASI_FILETYPE_REGULAR_FILE, __WASI_RIGHTS_FD_WRITE | __WASI_RIGHTS_FD_SEEK, 0);
  expect("file pwritev", pwritev(FD, some, 2, 0), 1, 0, 1);
  puts(failures ? "FAIL writev errors" : "ok writev errors");
  return failures != 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -Wl,--gc-sections \
  -Wl,--wrap=__imported_wasi_snapshot_preview1_fd_write \
  -Wl,--wrap=__imported_wasi_snapshot_preview1_fd_pwrite -Wl,--wrap=__wasi_fd_fdstat_get \
  -Wl,--max-memory=268435456 "$work/writev-empty.c" -o "$work/writev-empty.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  writev_wasmtime=()
  if [[ "$target" == *-threads ]]; then
    writev_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  if ! "$WASMTIME" run "${writev_wasmtime[@]}" "$work/writev-empty.wasm" \
    > "$work/writev-empty.out" 2>&1; then
    echo "FAIL: the empty writev guest failed under Wasmtime:" >&2
    cat "$work/writev-empty.out" >&2
    exit 1
  fi
fi

# 2j. A Waffle pollfd without a read or write direction watches only ERR, HUP and NVAL.
#     A plain link keeps Preview 1's handling of zero events and POLLPRI. Record the
#     subscriptions and answer them under Wasmtime in both builds.
cat > "$work/poll-fd-state.c" <<'EOF'
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <sys/select.h>
#ifdef PROFILE
#define __WAFFLE_PROFILE_HOOKS_DEFINED
#endif
#include <wasi/api.h>
#include <wasi/waffle_posix.h>
#ifdef PROFILE
__wasi_eventtype_t __waffle_poll_fd_state_hook(void) { return __WAFFLE_EVENTTYPE_FD_STATE; }
static int pauses;
int __waffle_select_pause_hook(void) {
  pauses++;
  errno = EINTR;
  return -1;
}
#endif
#define REVENTS __WAFFLE_EVENTRWFLAGS_REVENTS
// What the last poll subscribed for fd 3, and the flags and errno the answer carries.
static int fd_subscriptions, clocks, waits;
static __wasi_eventtype_t subscribed_tag;
static __wasi_eventrwflags_t answer_flags;
static __wasi_errno_t answer_error;
__wasi_errno_t __real___wasi_fd_fdstat_get(__wasi_fd_t, __wasi_fdstat_t *);
__wasi_errno_t __wrap___wasi_fd_fdstat_get(__wasi_fd_t fd, __wasi_fdstat_t *stat) {
  if (fd != 3) return __real___wasi_fd_fdstat_get(fd, stat);
  *stat = (__wasi_fdstat_t){0};
  return answer_error;
}
__wasi_errno_t __wrap___imported_wasi_snapshot_preview1_poll_oneoff(
    const __wasi_subscription_t *in, __wasi_event_t *out, __wasi_size_t count,
    __wasi_size_t *ready) {
  // A repeated wait on a level-triggered hangup would spin. Bound the script
  // and make any second call visible to the assertion.
  if (++waits > 1) return __WASI_ERRNO_INTR;
  __wasi_size_t n = 0;
  fd_subscriptions = clocks = 0;
  for (__wasi_size_t i = 0; i < count; i++) {
    __wasi_eventtype_t type = in[i].u.tag;
    if (type == __WASI_EVENTTYPE_CLOCK) {
      clocks++;
      out[n++] = (__wasi_event_t){.type = type};
      continue;
    }
    fd_subscriptions++;
    __wasi_eventrwflags_t flags = answer_flags;
    __wasi_errno_t error = 0;
    if (in[i].u.u.fd_read.file_descriptor == 3) {
      subscribed_tag = type;
      error = answer_error;
    } else if (type == __WASI_EVENTTYPE_FD_READ) {
      flags = REVENTS | __WAFFLE_EVENTRWFLAGS_IN;
    } else if (type == __WASI_EVENTTYPE_FD_WRITE) {
      flags = REVENTS | __WAFFLE_EVENTRWFLAGS_OUT;
    }
    if (flags == 0 && error == 0) continue;
    out[n] = (__wasi_event_t){.userdata = in[i].userdata, .error = error, .type = type};
    out[n].fd_readwrite.flags = flags;
    n++;
  }
  *ready = n;
  return 0;
}
static int failures;
static void expect_poll(const char *label, short events, __wasi_eventrwflags_t flags,
                        __wasi_errno_t error, int subscriptions, short want) {
  waits = fd_subscriptions = clocks = 0;
  subscribed_tag = __WASI_EVENTTYPE_CLOCK;
  answer_flags = flags;
  answer_error = error;
  struct pollfd entry = {.fd = 3, .events = events};
  int got = poll(&entry, 1, 0);
  if (got == (want != 0) && entry.revents == want && clocks == 1 &&
      fd_subscriptions == subscriptions &&
      (subscriptions == 0 || subscribed_tag == __WAFFLE_EVENTTYPE_FD_STATE))
    return;
  printf("FAIL poll %s: %d revents 0x%x, %d subscriptions with tag %d, %d clocks; want 0x%x and %d\n",
         label, got, entry.revents, fd_subscriptions, subscribed_tag, clocks, want, subscriptions);
  failures++;
}
#ifdef PROFILE
static void expect_select_waits(void) {
  fd_set except, reads;
  FD_ZERO(&except);
  FD_SET(3, &except);
  struct timeval timeout = {.tv_sec = 1};
  answer_flags = REVENTS | __WAFFLE_EVENTRWFLAGS_HUP;
  waits = 0;
  int got = select(4, NULL, NULL, &except, &timeout);
  if (got != 0 || FD_ISSET(3, &except) || waits != 1 || clocks != 1 || fd_subscriptions != 0) {
    puts("FAIL select must wait for the clock alone on an except-only hangup");
    failures++;
  }

  FD_ZERO(&except);
  FD_SET(3, &except);
  answer_flags = REVENTS | __WAFFLE_EVENTRWFLAGS_ERR;
  waits = 0;
  errno = 0;
  got = pselect(4, NULL, NULL, &except, NULL, NULL);
  if (got != -1 || errno != EINTR || pauses != 1 || waits != 0) {
    puts("FAIL select without a timeout must wait for a signal on an except-only error");
    failures++;
  }

  // A different fd can still wake the wait, even if it is also in exceptfds.
  FD_ZERO(&except);
  FD_SET(3, &except);
  FD_SET(4, &except);
  FD_ZERO(&reads);
  FD_SET(4, &reads);
  waits = 0;
  got = pselect(5, &reads, NULL, &except, NULL, NULL);
  if (got != 1 || !FD_ISSET(4, &reads) || FD_ISSET(3, &except) || FD_ISSET(4, &except) ||
      waits != 1 || fd_subscriptions != 1 || clocks != 0) {
    puts("FAIL select mixed wait must subscribe only to the read direction");
    failures++;
  }

  FD_ZERO(&except);
  FD_SET(3, &except);
  answer_error = __WASI_ERRNO_BADF;
  answer_flags = REVENTS | __WAFFLE_EVENTRWFLAGS_NVAL;
  waits = pauses = 0;
  errno = 0;
  got = select(4, NULL, NULL, &except, NULL);
  if (got != -1 || errno != EBADF || pauses != 0) {
    puts("FAIL select closed exception descriptor must fail with EBADF");
    failures++;
  }
}
#endif

int main(void) {
#ifdef PROFILE
  // Readable and writable with nothing wrong: the host does not fire, and poll reports nothing.
  expect_poll("quiet", 0, 0, 0, 1, 0);
  expect_poll("hangup", 0, REVENTS | __WAFFLE_EVENTRWFLAGS_HUP, 0, 1, POLLHUP);
  expect_poll("reset", 0, REVENTS | __WAFFLE_EVENTRWFLAGS_ERR | __WAFFLE_EVENTRWFLAGS_HUP, 0, 1,
              POLLERR | POLLHUP);
  expect_poll("closed", 0, REVENTS | __WAFFLE_EVENTRWFLAGS_NVAL, __WASI_ERRNO_BADF, 1, POLLNVAL);
  // A state the host reports is masked to the events asked for, which are none.
  expect_poll("readable", 0, REVENTS | __WAFFLE_EVENTRWFLAGS_IN | __WAFFLE_EVENTRWFLAGS_HUP, 0, 1,
              POLLHUP);
  expect_poll("pri quiet", POLLPRI, 0, 0, 1, 0);
  expect_poll("pri closed", POLLPRI, REVENTS | __WAFFLE_EVENTRWFLAGS_NVAL, __WASI_ERRNO_BADF,
              1, POLLNVAL);
  expect_poll("output bits", POLLERR, REVENTS | __WAFFLE_EVENTRWFLAGS_HUP, 0, 1, POLLHUP);
  // Two directions on one descriptor count once. The clock and negative fd count zero.
  struct pollfd mixed[] = {{.fd = 3, .events = POLLPRI}, {.fd = 4, .events = POLLIN | POLLOUT},
                           {.fd = -1, .revents = POLLNVAL}, {.fd = 3, .events = 0}};
  struct timespec zero = {0};
  waits = 0;
  subscribed_tag = __WASI_EVENTTYPE_CLOCK;
  answer_flags = REVENTS | __WAFFLE_EVENTRWFLAGS_IN | __WAFFLE_EVENTRWFLAGS_HUP;
  int got = ppoll(mixed, 4, &zero, NULL);
  if (got != 3 || mixed[0].revents != POLLHUP || mixed[1].revents != (POLLIN | POLLOUT) ||
      mixed[2].revents != 0 || mixed[3].revents != POLLHUP || fd_subscriptions != 4 ||
      subscribed_tag != __WAFFLE_EVENTTYPE_FD_STATE || clocks != 1) {
    printf("FAIL mixed ppoll: %d ready, %d fd subscriptions, %d clocks\n", got, fd_subscriptions,
           clocks);
    failures++;
  }
  expect_select_waits();
  puts(failures ? "FAIL poll fd state" : "ok poll fd state");
#else
  expect_poll("stock", 0, REVENTS | __WAFFLE_EVENTRWFLAGS_HUP, 0, 0, 0);
  struct pollfd pri = {.fd = 3, .events = POLLPRI};
  errno = 0;
  if (poll(&pri, 1, 0) != -1 || errno != ENOSYS) {
    puts("FAIL stock POLLPRI expected ENOSYS");
    failures++;
  }
  struct pollfd output = {.fd = 3, .events = POLLERR};
  errno = 0;
  if (poll(&output, 1, 0) != -1 || errno != ENOSYS) {
    puts("FAIL stock output-only mask expected ENOSYS");
    failures++;
  }
  waits = 0;
  struct pollfd mixed[] = {pri, {.fd = 4, .events = POLLIN}};
  if (poll(mixed, 2, 0) != 1 || mixed[0].revents || mixed[1].revents != POLLIN ||
      fd_subscriptions != 1 || clocks != 1) {
    puts("FAIL stock mixed POLLPRI must subscribe only to the reader and clock");
    failures++;
  }
  fd_set except;
  FD_ZERO(&except);
  FD_SET(3, &except);
  errno = 0;
  if (select(4, NULL, NULL, &except, NULL) != -1 || errno != ENOSYS) {
    puts("FAIL stock except-only select expected ENOSYS");
    failures++;
  }
  puts(failures ? "FAIL stock poll fd state" : "ok stock poll fd state");
#endif
  return failures != 0;
}
EOF
for variant in profile stock; do
  variant_flags=()
  if [[ "$variant" == profile ]]; then
    variant_flags+=(-DPROFILE)
  fi
  "$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror -Wl,--gc-sections \
    -I "$repo_root/libc-bottom-half/headers/private" \
    -Wl,--wrap=__imported_wasi_snapshot_preview1_poll_oneoff \
    -Wl,--wrap=__wasi_fd_fdstat_get "${variant_flags[@]}" -Wl,--max-memory=268435456 \
    "$work/poll-fd-state.c" -o "$work/poll-fd-state-$variant.wasm"
done
if [[ -n "${WASMTIME:-}" ]]; then
  poll_state_wasmtime=()
  if [[ "$target" == *-threads ]]; then
    poll_state_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  for variant in profile stock; do
    if ! "$WASMTIME" run "${poll_state_wasmtime[@]}" "$work/poll-fd-state-$variant.wasm" \
      > "$work/poll-fd-state-$variant.out" 2>&1; then
      echo "FAIL: the $variant poll fd state guest failed under Wasmtime:" >&2
      cat "$work/poll-fd-state-$variant.out" >&2
      exit 1
    fi
  done
fi

# 2k. Check ownership of the userspace working directory under sequential and concurrent changes.
source "$repo_root/scripts/chdir-ownership.sh"
source "$repo_root/scripts/profile-routing.sh"
source "$repo_root/scripts/signal-locks.sh"
source "$repo_root/scripts/vfork-state.sh"
source "$repo_root/scripts/fork-call.sh"

# 3. Fork-profile guest: imports runtime_proc.fork_{begin,exit,restore} and uses exnref EH tag.
cat > "$work/fork.c" <<'EOF'
#include <unistd.h>
#include <sys/wait.h>
int main(void) {
  pid_t pid = fork();
  if (pid == 0) _exit(0);
  int st = 0;
  waitpid(pid, &st, 0);
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -D_WAFFLE_FORK_PROFILE \
  -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false \
  -Wl,--max-memory=268435456 \
  -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false \
  "$work/fork.c" "$libdir/waffle-process.o" "$libdir/waffle-fork.o" \
  -lsetjmp -o "$work/fork.wasm"
fork_info=$(inspect_wasm "$work/fork.wasm")
for spec in \
  "fork_begin:()->(i32)" \
  "fork_exit:(i32)->(i32)" \
  "fork_restore:()->(i32)" \
  "waitid:(i32,i32,i32,i32)->(i32)"; do
  if ! grep -qx "IMPORT=runtime_proc.$spec" <<< "$fork_info"; then
    echo "FAIL: fork-profile guest missing runtime_proc.$spec import" >&2
    exit 1
  fi
done
if grep -Eq '^IMPORT=runtime_proc\.(wait|wait_pid):' <<< "$fork_info"; then
  echo "FAIL: fork-profile guest still imported retired runtime_proc.wait/wait_pid" >&2
  exit 1
fi
if ! grep -Eq '^TAGS=[1-9]' <<< "$fork_info"; then
  echo "FAIL: fork-profile guest missing Wasm exception tag" >&2
  exit 1
fi

# GNU gettid returns the public task ID through the process profile only.
cat > "$work/gettid.c" <<'EOF'
#define _GNU_SOURCE
#include <unistd.h>
static pid_t (*const task_id)(void) = gettid;
int main(void) { return task_id() <= 0; }
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -Wl,--max-memory=268435456 "$work/gettid.c" "$libdir/waffle-process.o" -o "$work/gettid.wasm"
task_info=$(inspect_wasm "$work/gettid.wasm")
if ! grep -Fxq 'IMPORT=runtime_proc.thread_id:()->(i32)' <<< "$task_info"; then
  echo "FAIL: gettid missing runtime_proc.thread_id" >&2
  exit 1
fi
if grep -Fq 'IMPORT=runtime_proc.thread_id:' <<< "$fork_info"; then
  echo "FAIL: fork retained unused runtime_proc.thread_id" >&2
  exit 1
fi

source "$repo_root/scripts/shared-memory.sh"
source "$repo_root/scripts/pthread-names.sh"
source "$repo_root/scripts/tmpfile.sh"
source "$repo_root/scripts/fsinfo.sh"
source "$repo_root/scripts/c11-threads.sh"
source "$repo_root/scripts/rt-signals.sh"
source "$repo_root/scripts/pthread-kill.sh"
source "$repo_root/scripts/pthread-cancel.sh"
source "$repo_root/scripts/thread-exit.sh"
source "$repo_root/scripts/rlimit.sh"
source "$repo_root/scripts/lockf.sh"
source "$repo_root/scripts/sysconf.sh"
source "$repo_root/scripts/pathconf.sh"
source "$repo_root/scripts/scheduling.sh"
source "$repo_root/scripts/dirent.sh"
source "$repo_root/scripts/cpu-clocks.sh"
source "$repo_root/scripts/process-time.sh"
source "$repo_root/scripts/open-path.sh"
source "$repo_root/scripts/pty.sh"
source "$repo_root/scripts/getrandom.sh"
source "$repo_root/scripts/main-archive.sh"
source "$repo_root/scripts/program-name.sh"
source "$repo_root/scripts/long-double.sh"
source "$repo_root/scripts/inverse-trig.sh"
source "$repo_root/scripts/popen.sh"
source "$repo_root/scripts/pipe2.sh"
source "$repo_root/scripts/sem-open.sh"
source "$repo_root/scripts/ppoll-mask.sh"
source "$repo_root/scripts/poll-lists.sh"
source "$repo_root/scripts/idle-sleep.sh"
source "$repo_root/scripts/setvbuf.sh"
source "$repo_root/scripts/stdio-buffers.sh"
source "$repo_root/scripts/stdio-writes.sh"
source "$repo_root/scripts/unread-input.sh"
source "$repo_root/scripts/stdout-buffer.sh"
source "$repo_root/scripts/flush-threads.sh"
source "$repo_root/scripts/stdio-dispatch.sh"
source "$repo_root/scripts/tz-hardening.sh"
source "$repo_root/scripts/strftime.sh"
source "$repo_root/scripts/sharp-s.sh"
source "$repo_root/scripts/iconv-missing.sh"
source "$repo_root/scripts/iconv-cp932.sh"
source "$repo_root/scripts/getopt.sh"

# A language runtime may need a null handle before main, with no preopened root.
# Linking the process profile alone must not add this import.
cat > "$work/fill-stdio.c" <<'EOF'
#include <unistd.h>
int main(void) { return __waffle_fill_stdio(STDIN_FILENO); }
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -Wl,--max-memory=268435456 "$work/fill-stdio.c" "$libdir/waffle-process.o" \
  -o "$work/fill-stdio.wasm"
fill_info=$(inspect_wasm "$work/fill-stdio.wasm")
if ! grep -Fxq 'IMPORT=runtime_proc.fill_stdio:(i32)->(i32)' <<< "$fill_info"; then
  echo "FAIL: process profile missing runtime_proc.fill_stdio" >&2
  exit 1
fi
if grep -Fq 'IMPORT=runtime_proc.fill_stdio:' <<< "$fork_info"; then
  echo "FAIL: process profile retained unused runtime_proc.fill_stdio" >&2
  exit 1
fi

# 3b. Continuation-profile fork(): waffle-continuation-fork.o defines a real fork() that the
#     wafflify pass transforms. Checks:
#     - the object's runtime imports are exactly fork_reserve, fork_resume, the wafflify.suspend
#       intrinsic and, without threads, the deferral's signal, and its arena is a 64 KiB,
#       16-byte-aligned .bss buffer;
#     - a guest using <unistd.h> with -D_WAFFLE_CONTINUATION_FORK links with the object, gets
#       a function (not a macro) and imports none of the Phase 1 fork calls;
#     - an autoconf-style probe that declares fork() itself links with the object and fails
#       without it, so a stock build never detects fork();
#     - the two fork profiles cannot be selected together;
#     - the private profile defers after reserve. Threads defer before acquiring
#       the registry and creation locks and release both before dispatch.
continuation_object="$libdir/waffle-continuation-fork.o"
continuation_object_info=$(inspect_wasm "$continuation_object")
continuation_runtime_imports=$(printf '%s\n' "$continuation_object_info" |
  grep -E '^IMPORT=(runtime_proc|wafflify)\.' | LC_ALL=C sort || true)
expected_continuation_imports="IMPORT=runtime_proc.fork_reserve:()->(i32)
IMPORT=runtime_proc.fork_resume:()->(i32)
IMPORT=runtime_proc.signal:(i32,i32)->(i32)
IMPORT=wafflify.suspend:(i32,i32)->(i32)"
# With threads, libc.a defers signals for both forks.
if [[ "$target" == *-threads ]]; then
  expected_continuation_imports=$(grep -v '\.signal:' <<< "$expected_continuation_imports")
fi
if [[ "$continuation_runtime_imports" != "$expected_continuation_imports" ]]; then
  echo "FAIL: waffle-continuation-fork.o runtime imports differ; got:" >&2
  printf '%s\n' "$continuation_runtime_imports" >&2
  exit 1
fi
if ! grep -qx 'SEGMENT=.bss.__waffle_fork_arena:16' <<< "$continuation_object_info"; then
  echo "FAIL: waffle-continuation-fork.o has no 16-byte-aligned .bss.__waffle_fork_arena segment" >&2
  exit 1
fi
continuation_symbols=$("$sdk/bin/llvm-nm" --print-size "$continuation_object")
if ! grep -Eq '^[0-9a-f]+ 00010000 [DdBb] __waffle_fork_arena$' <<<"$continuation_symbols"; then
  echo "FAIL: __waffle_fork_arena is not 64 KiB:" >&2
  printf '%s\n' "$continuation_symbols" >&2
  exit 1
fi

continuation_flags=()
if [[ "$target" == *-threads ]]; then
  continuation_flags+=(-pthread)
fi
# Only a test build of the source can change the arena size.
readonly musl_internal_includes=(-I "$repo_root/libc-top-half/musl/src/include"
  -I "$repo_root/libc-top-half/musl/src/internal" -I "$repo_root/libc-top-half/musl/arch/wasm32"
  -I "$repo_root/libc-top-half/musl/arch/generic" -I "$repo_root/libc-top-half/headers/private"
  -I "$repo_root/libc-bottom-half/headers/private")
"$clang" --target="$target" --sysroot="$sysroot" -O2 "${continuation_flags[@]}" \
  "${musl_internal_includes[@]}" \
  -D__WAFFLE_TEST_FORK_ARENA_BYTES=4096 \
  -c "$repo_root/libc-bottom-half/sources/waffle-continuation-fork.c" -o "$work/test-arena.o"
test_arena_symbols=$("$sdk/bin/llvm-nm" --print-size "$work/test-arena.o")
if ! grep -Eq '^[0-9a-f]+ 00001000 [DdBb] __waffle_fork_arena$' <<< "$test_arena_symbols"; then
  echo "FAIL: __WAFFLE_TEST_FORK_ARENA_BYTES does not size the test arena" >&2
  exit 1
fi
cat > "$work/continuation-fork.c" <<'EOF'
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef fork
#error "fork must be a function in the continuation profile"
#endif
static void prepare(void) {}
int main(void) {
  if (pthread_atfork(prepare, 0, 0) != 0) return 2;
  pid_t pid = fork();
  if (pid == 0) _exit(0);
  int st = 0;
  return pid < 0 || waitpid(pid, &st, 0) != pid;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${continuation_flags[@]}" \
  -D_WAFFLE_CONTINUATION_FORK -Wl,--max-memory=268435456 \
  "$work/continuation-fork.c" "$libdir/waffle-process.o" \
  "$continuation_object" -o "$work/continuation-fork.wasm"
continuation_info=$(inspect_wasm "$work/continuation-fork.wasm")
for spec in \
  "runtime_proc.fork_reserve:()->(i32)" \
  "runtime_proc.fork_resume:()->(i32)" \
  "wafflify.suspend:(i32,i32)->(i32)"; do
  if ! grep -qx "IMPORT=$spec" <<< "$continuation_info"; then
    echo "FAIL: continuation-profile guest missing $spec import" >&2
    exit 1
  fi
done
if grep -Eq '^IMPORT=runtime_proc\.fork_(begin|exit|restore):' <<< "$continuation_info"; then
  echo "FAIL: continuation-profile guest imported a Phase 1 fork call" >&2
  exit 1
fi
if [[ $(printf '%s\n' "$continuation_info" | grep -c '^IMPORT=wafflify\.') != 1 ]]; then
  echo "FAIL: continuation-profile guest imports more than wafflify.suspend" >&2
  exit 1
fi

cat > "$work/fork-probe.c" <<'EOF'
char fork(void);
int main(void) { return fork(); }
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 "${continuation_flags[@]}" \
  "$work/fork-probe.c" "$continuation_object" -o "$work/fork-probe.wasm"
# Each refusal must fail for its own reason: the stock link on the missing fork symbol, and the
# dual-profile compile on its own #error rather than another branch's.
if "$clang" --target="$target" --sysroot="$sysroot" -O2 "${continuation_flags[@]}" \
  "$work/fork-probe.c" -o "$work/fork-probe-stock.wasm" 2> "$work/fork-probe-stock.err"; then
  echo "FAIL: a stock link resolves fork() without waffle-continuation-fork.o" >&2
  exit 1
fi
if ! grep -q 'undefined symbol: fork$' "$work/fork-probe-stock.err"; then
  echo "FAIL: the stock fork() probe failed for another reason:" >&2
  cat "$work/fork-probe-stock.err" >&2
  exit 1
fi
if printf '#include <unistd.h>\n' | "$clang" --target="$target" --sysroot="$sysroot" \
  -D_WAFFLE_FORK_PROFILE -D_WAFFLE_CONTINUATION_FORK -fsyntax-only -x c - \
  2> "$work/both-profiles.err"; then
  echo "FAIL: <unistd.h> accepted both fork profiles" >&2
  exit 1
fi
if ! grep -qF 'error: "_WAFFLE_FORK_PROFILE and _WAFFLE_CONTINUATION_FORK select different fork() implementations"' \
  "$work/both-profiles.err"; then
  echo "FAIL: <unistd.h> rejected both fork profiles for another reason:" >&2
  cat "$work/both-profiles.err" >&2
  exit 1
fi

continuation_func() {
  printf '%s\n' "$continuation_info" | sed -n "s/^FUNC=$1://p"
}
readonly rp_signal_critical_enter=$(rp_mode RP_SIGNAL_CRITICAL_ENTER)
readonly rp_signal_critical_exit_dispatch=$(rp_mode RP_SIGNAL_CRITICAL_EXIT_DISPATCH)
if [[ -z "$rp_signal_critical_enter" || -z "$rp_signal_critical_exit_dispatch" ]]; then
  echo "FAIL: cannot read the RP_SIGNAL_CRITICAL_* modes from $modes_header" >&2
  exit 1
fi
fork_call_names=()
fork_functions=(__fork_prepare __fork_unlock __fork_complete __waffle_rp_fork_reserve
  __waffle_rp_fork_resume __waffle_rp_signal __wafflify_suspend)
if [[ "$target" == *-threads ]]; then
  fork_functions=(__waffle_fork_begin __waffle_fork_take_locks __waffle_fork_drop_locks __waffle_fork_end
    __waffle_rp_fork_reserve __waffle_rp_fork_resume __wafflify_suspend)
fi
for name in "${fork_functions[@]}"; do
  idx=$(continuation_func "$name")
  if [[ -z "$idx" ]]; then
    echo "FAIL: continuation-profile guest has no function named $name" >&2
    exit 1
  fi
  fork_call_names+=("$idx=$name")
done
# Each call fork() makes, named, in code order. runtime_proc.signal is shown with its mode.
fork_calls=$("$objdump" --disassemble-symbols=fork "$work/continuation-fork.wasm" |
  awk -F'\t' -v names="${fork_call_names[*]}" '
    BEGIN {
      n = split(names, pairs, " ")
      for (i = 1; i <= n; i++) { split(pairs[i], kv, "="); name[kv[1]] = kv[2] }
    }
    $2 == "i32.const" { last = $3; next }
    $2 == "call" && ($3 + 0) in name {
      callee = name[$3 + 0]
      if (callee == "__waffle_rp_signal") callee = callee ":" last
      printf "%s ", callee
    }
  ')
expected_fork_calls="__fork_prepare __waffle_rp_fork_reserve __fork_unlock __fork_complete \
__waffle_rp_signal:$rp_signal_critical_enter __wafflify_suspend __waffle_rp_fork_resume \
__fork_unlock __waffle_rp_signal:$rp_signal_critical_exit_dispatch __fork_complete "
if [[ "$target" == *-threads ]]; then
  expected_fork_calls="__waffle_fork_begin __waffle_fork_take_locks __waffle_fork_end __waffle_rp_fork_reserve \
__wafflify_suspend __waffle_rp_fork_resume __waffle_fork_drop_locks __waffle_fork_end "
fi
if [[ "$fork_calls" != "$expected_fork_calls" ]]; then
  echo "FAIL: fork() calls [${fork_calls}], expected [${expected_fork_calls}]" >&2
  exit 1
fi

# 3c. fork()'s control flow against stub runtimes. Two stub modules stand in for the runtime and the
#     pass: runtime_proc scripts fork_reserve, wafflify.suspend and fork_resume results and
#     logs every call, with runtime_proc.signal logged by its deferral mode, and wafflify
#     forwards suspend to it so both share one log. The guest's atfork handlers log through
#     the same stub, so one trace orders handlers and runtime calls:
#     P prepare, R fork_reserve, E deferral on, S suspend (arena 16-byte aligned, len 64 KiB),
#     M fork_resume, X deferral off and dispatch, A parent handler, C child handler.
#     With WASMTIME set, the guest runs each case and checks the trace, return value and errno,
#     and a suspend that does not report a resume must trap in fork(). vfork() runs no handlers,
#     and says that it is one (V) before it reserves.
cat > "$work/stub-runtime-proc.c" <<'EOF'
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
EXPORT("stub_mark") void stub_mark(int event) { mark(event); }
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
  else if (sig == 0 && mode == (RP_SIGNAL_CRITICAL_ENTER | RP_SIGNAL_FLAG_VFORK))
    mark('V');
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
cat > "$work/stub-wafflify.c" <<'EOF'
__attribute__((__import_module__("runtime_proc"), __import_name__("stub_suspend")))
int stub_suspend(int arena, int len);
__attribute__((__export_name__("suspend"))) int suspend(int arena, int len) {
  return stub_suspend(arena, len);
}
EOF
cat > "$work/fork-flow.c" <<'EOF'
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define STUB(name) __attribute__((__import_module__("runtime_proc"), __import_name__(name)))
STUB("stub_configure") void stub_configure(int reserve, int suspend, int resume);
STUB("stub_mark") void stub_mark(int event);
STUB("stub_event_count") int stub_event_count(void);
STUB("stub_event") int stub_event(int index);

#define RESUMED 1
#define CHILD_PID 4242

static void prepare(void) { stub_mark('P'); }
static void parent(void) { stub_mark('A'); }
static void child(void) { stub_mark('C'); }

static int check_call(pid_t (*call)(void), const char *name, int reserve, int resume,
                      pid_t want_ret, int want_errno, const char *want_trace) {
  stub_configure(reserve, RESUMED, resume);
  errno = 0;
  pid_t ret = call();
  int err = errno;
  char trace[33];
  int n = stub_event_count();
  for (int i = 0; i < n; i++)
    trace[i] = (char)stub_event(i);
  trace[n] = '\0';
  int ok = ret == want_ret && err == want_errno && strcmp(trace, want_trace) == 0;
  printf("%s %s: returned %d, errno %d, trace %s (want %d, errno %d, trace %s)\n",
         ok ? "ok" : "FAIL", name, (int)ret, err, trace, (int)want_ret, want_errno, want_trace);
  return !ok;
}
static int check(const char *name, int reserve, int resume, pid_t want_ret, int want_errno,
                 const char *want_trace) {
  return check_call(fork, name, reserve, resume, want_ret, want_errno, want_trace);
}

int main(int argc, char **argv) {
  if (pthread_atfork(prepare, parent, child) != 0)
    return 2;
  if (argc > 1 && strcmp(argv[1], "suspend-not-resumed") == 0) {
    stub_configure(0, 0, CHILD_PID);
    fork();
    puts("FAIL suspend-not-resumed: fork() returned");
    return 1;
  }
  int failed = 0;
#ifdef __wasm_atomics__
  failed |= check("reserve refused", -EAGAIN, CHILD_PID, -1, EAGAIN, "PERXA");
  failed |= check("parent", 0, CHILD_PID, CHILD_PID, 0, "PERSMXA");
  failed |= check("resume error", 0, -ENOMEM, -1, ENOMEM, "PERSMXA");
  failed |= check("child", 0, 0, 0, 0, "PERSMXC");
#else
  failed |= check("reserve refused", -EAGAIN, CHILD_PID, -1, EAGAIN, "PRA");
  failed |= check("parent", 0, CHILD_PID, CHILD_PID, 0, "PRESMXA");
  failed |= check("child", 0, 0, 0, 0, "PRESMXC");
  failed |= check("resume error", 0, -ENOMEM, -1, ENOMEM, "PRESMXA");
  failed |= check_call(vfork, "vfork refused", -EAGAIN, CHILD_PID, -1, EAGAIN, "VRX");
  failed |= check_call(vfork, "vfork parent", 0, CHILD_PID, CHILD_PID, 0, "VRSMX");
  failed |= check_call(vfork, "vfork child", 0, 0, 0, 0, "VRSMX");
#endif
  return failed;
}
EOF
"$clang" --target=wasm32 -O2 -nostdlib -Wall -Werror -I "$repo_root/libc-bottom-half/headers/private" \
  -Wl,--no-entry "$work/stub-runtime-proc.c" -o "$work/stub-runtime-proc.wasm"
"$clang" --target=wasm32 -O2 -nostdlib -Wall -Werror -Wl,--no-entry \
  "$work/stub-wafflify.c" -o "$work/stub-wafflify.wasm"
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${continuation_flags[@]}" \
  -D_WAFFLE_CONTINUATION_FORK -Wl,--max-memory=268435456 \
  "$work/fork-flow.c" "$continuation_object" -o "$work/fork-flow.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  fork_flow_wasmtime=(--preload "runtime_proc=$work/stub-runtime-proc.wasm"
    --preload "wafflify=$work/stub-wafflify.wasm")
  if [[ "$target" == *-threads ]]; then
    fork_flow_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  if ! "$WASMTIME" run "${fork_flow_wasmtime[@]}" "$work/fork-flow.wasm" \
    > "$work/fork-flow.out" 2>&1; then
    echo "FAIL: fork() control flow against the stub runtime:" >&2
    cat "$work/fork-flow.out" >&2
    exit 1
  fi
  if "$WASMTIME" run "${fork_flow_wasmtime[@]}" "$work/fork-flow.wasm" suspend-not-resumed \
    > "$work/fork-trap.out" 2>&1; then
    echo "FAIL: fork() continued after suspend reported no resume:" >&2
    cat "$work/fork-trap.out" >&2
    exit 1
  fi
  if ! grep -qF 'wasm `unreachable` instruction executed' "$work/fork-trap.out" ||
    ! grep -Eq '^ +0: +0x[0-9a-f]+ - .*!fork$' "$work/fork-trap.out"; then
    echo "FAIL: fork() did not trap when suspend reported no resume:" >&2
    cat "$work/fork-trap.out" >&2
    exit 1
  fi
fi

# 4. Sockets guest: --gc-sections drops unused runtime_net imports; used socket()/sendmsg()/recvmsg()
#    keep their own runtime_net imports with zero runtime_proc leakage.
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 -Wl,-Map="$work/sockets-unused.map" \
  "$work/stock.c" "$libdir/waffle-sockets.o" -o "$work/sockets-unused.wasm"
refuse_import '^IMPORT=runtime_net\.' "$work/sockets-unused.wasm" \
  "unused waffle-sockets.o leaked runtime_net imports under --gc-sections"

cat > "$work/sockets-used.c" <<'EOF'
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>
int main(void) {
  int sv[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) return 1;
  char a[2] = "ab", b[2] = "cd";
  struct iovec siov[2] = {{a, 2}, {b, 2}};
  struct msghdr smsg = {0};
  smsg.msg_iov = siov;
  smsg.msg_iovlen = 2;
  (void)sendmsg(sv[0], &smsg, 0);
  struct msghdr rmsg = {0};
  rmsg.msg_iov = siov;
  rmsg.msg_iovlen = 2;
  (void)recvmsg(sv[1], &rmsg, 0);
  close(sv[0]);
  close(sv[1]);
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/sockets-used.c" "$libdir/waffle-sockets.o" -o "$work/sockets-used.wasm"
sock_info=$(inspect_wasm "$work/sockets-used.wasm")
message_imports=(
  "sendmsg:(i32,i32,i32,i32,i32,i32,i32,i32,i32)->(i32)"
  "recvmsg:(i32,i32,i32,i32,i32,i32,i32,i32,i32,i32,i32)->(i32)"
)
for spec in \
  "socketpair:(i32,i32,i32,i32)->(i32)" \
  "${message_imports[@]}"; do
  if ! grep -qx "IMPORT=runtime_net.$spec" <<< "$sock_info"; then
    echo "FAIL: sockets guest missing runtime_net.$spec import" >&2
    exit 1
  fi
done

# Verify <sys/socket.h> stays C89/ANSI-clean.
cat > "$work/socket-c89.c" <<'EOF'
#include <sys/socket.h>
int waffle_socket_c89_check(void) { return SO_PEERCRED + SCM_RIGHTS; }
EOF
"$clang" --target="$target" --sysroot="$sysroot" -std=c89 -pedantic -Werror -c \
  "$work/socket-c89.c" -o "$work/socket-c89.o"
"$clang" --target="$target" --sysroot="$sysroot" -ansi -pedantic -Werror -c \
  "$work/socket-c89.c" -o "$work/socket-ansi.o"

# Exercise the installed adapter without a live network.
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -Wl,--gc-sections,--fatal-warnings,--max-memory=268435456 \
  -Wl,--wrap=__waffle_rn_sendmsg,--wrap=__waffle_rn_recvmsg,--wrap=__waffle_rn_getsockopt,--wrap=__waffle_rn_setsockopt \
  "$repo_root/scripts/socket-rights.c" "$libdir/waffle-sockets.o" -o "$work/socket-rights.wasm"

# 4b. UDP guest: SOCK_DGRAM with sendto()/recvfrom() imports the datagram calls, and C's
#     MSG_TRUNC is 0x20, distinct from MSG_PEEK.
cat > "$work/sockets-udp.c" <<'EOF'
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
_Static_assert(MSG_TRUNC == 0x20 && MSG_PEEK == 1, "C MSG_TRUNC");
int main(void) {
  int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0) return 1;
  struct sockaddr_in to = {0};
  to.sin_family = AF_INET;
  to.sin_port = htons(9);
  to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  char byte = 'x';
  (void)sendto(fd, &byte, 1, 0, (struct sockaddr *)&to, sizeof(to));
  struct sockaddr_storage from;
  socklen_t from_len = sizeof(from);
  (void)recvfrom(fd, &byte, 1, MSG_TRUNC | MSG_DONTWAIT, (struct sockaddr *)&from, &from_len);
  close(fd);
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/sockets-udp.c" "$libdir/waffle-sockets.o" -o "$work/sockets-udp.wasm"
udp_info=$(inspect_wasm "$work/sockets-udp.wasm")
if grep -Eq '^IMPORT=runtime_net\.(sendmsg|recvmsg):' <<< "$udp_info"; then
  echo "FAIL: sendto/recvfrom retained unused message imports" >&2
  exit 1
fi
for spec in \
  "socket:(i32,i32,i32,i32)->(i32)" \
  "sendto:(i32,i32,i32,i32,i32,i32,i32)->(i32)" \
  "recvfrom:(i32,i32,i32,i32,i32,i32,i32,i32)->(i32)"; do
  if ! grep -qx "IMPORT=runtime_net.$spec" <<< "$udp_info"; then
    echo "FAIL: UDP sockets guest missing runtime_net.$spec import" >&2
    exit 1
  fi
done
if grep -q '^IMPORT=runtime_proc\.' <<< "$sock_info"; then
  echo "FAIL: buffered sockets guest without signals leaked runtime_proc imports" >&2
  exit 1
fi
if grep -q '^EXPORT=0:__waffle_signal_dispatch' <<< "$sock_info"; then
  echo "FAIL: buffered sockets guest without signals exported __waffle_signal_dispatch" >&2
  exit 1
fi

source "$repo_root/scripts/ifaddrs.sh"

# 4c. Resolver: musl's resolver is in waffle-sockets.o. A stock link that calls the netdb
#     functions gets libc.a's EAI_SYSTEM/ENOSYS stubs and no runtime_net imports, an unused
#     opt-in link keeps none of the resolver
#     under --gc-sections, and a used one imports runtime_net's datagram calls. With WASMTIME set,
#     the used guest also runs: numeric, AI_NUMERICHOST, AI_PASSIVE and /etc/hosts lookups, the
#     /etc/services database and getnameinfo, none of which reach the network.
cat > "$work/resolver.c" <<'EOF'
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <resolv.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

static int lookup(const char *host, const char *serv, int flags, int family,
                  const char *want_addr, int want_port) {
  struct addrinfo hints = {0}, *res = 0;
  hints.ai_flags = flags;
  hints.ai_family = family;
  hints.ai_socktype = SOCK_STREAM;
  int rc = getaddrinfo(host, serv, &hints, &res);
  if (rc != 0) {
    printf("FAIL getaddrinfo %s: %s\n", host ? host : "(null)", gai_strerror(rc));
    return 1;
  }
  char addr[INET6_ADDRSTRLEN] = "";
  int port = 0;
  if (res->ai_family == AF_INET) {
    const struct sockaddr_in *sin = (const void *)res->ai_addr;
    inet_ntop(AF_INET, &sin->sin_addr, addr, sizeof addr);
    port = ntohs(sin->sin_port);
  } else {
    const struct sockaddr_in6 *sin6 = (const void *)res->ai_addr;
    inet_ntop(AF_INET6, &sin6->sin6_addr, addr, sizeof addr);
    port = ntohs(sin6->sin6_port);
  }
  int ok = res->ai_next == 0 && strcmp(addr, want_addr) == 0 && port == want_port;
  printf("%s getaddrinfo %s -> %s port %d\n", ok ? "ok" : "FAIL", host ? host : "(null)", addr, port);
  freeaddrinfo(res);
  return !ok;
}

int main(void) {
  int failed = 0;
  failed |= lookup("192.0.2.7", "80", 0, AF_UNSPEC, "192.0.2.7", 80);
  failed |= lookup("2001:db8::1", "443", AI_NUMERICHOST, AF_INET6, "2001:db8::1", 443);
  failed |= lookup(0, "8080", AI_PASSIVE, AF_INET, "0.0.0.0", 8080);
  failed |= lookup("waffle-smoke.test", "waffle-smoke", 0, AF_INET, "198.51.100.9", 4242);

  struct addrinfo hints = {0}, *res = 0;
  hints.ai_flags = AI_NUMERICHOST;
  int rc = getaddrinfo("waffle-smoke.test", 0, &hints, &res);
  printf("%s AI_NUMERICHOST name -> %d\n", rc == EAI_NONAME ? "ok" : "FAIL", rc);
  failed |= rc != EAI_NONAME;
  rc = getaddrinfo("fe80::1%eth0", 0, &hints, &res);
  printf("%s named scope -> %d\n", rc == EAI_NONAME ? "ok" : "FAIL", rc);
  failed |= rc != EAI_NONAME;
  hints.ai_family = AF_INET6;
  rc = getaddrinfo("fe80::1%2", 0, &hints, &res);
  int scope_ok = rc == 0 && ((struct sockaddr_in6 *)res->ai_addr)->sin6_scope_id == 2;
  char scoped[NI_MAXHOST] = "";
  if (scope_ok)
    scope_ok = getnameinfo(res->ai_addr, res->ai_addrlen, scoped, sizeof scoped, 0, 0,
                           NI_NUMERICHOST) == 0 && strcmp(scoped, "fe80::1%2") == 0;
  if (rc == 0)
    freeaddrinfo(res);
  printf("%s numeric scope -> %s\n", scope_ok ? "ok" : "FAIL", scoped);
  failed |= !scope_ok;

  struct servent *se = getservbyname("waffle-smoke", "tcp");
  int se_ok = se && ntohs(se->s_port) == 4242;
  printf("%s getservbyname\n", se_ok ? "ok" : "FAIL");
  failed |= !se_ok;

  struct sockaddr_in sin = {0};
  sin.sin_family = AF_INET;
  sin.sin_port = htons(4242);
  inet_pton(AF_INET, "198.51.100.9", &sin.sin_addr);
  char host[NI_MAXHOST], serv[NI_MAXSERV];
  rc = getnameinfo((struct sockaddr *)&sin, sizeof sin, host, sizeof host, serv, sizeof serv, 0);
  int ni_ok = rc == 0 && strcmp(host, "waffle-smoke.test") == 0 && strcmp(serv, "waffle-smoke") == 0;
  printf("%s getnameinfo -> %s %s\n", ni_ok ? "ok" : "FAIL", rc == 0 ? host : "", rc == 0 ? serv : "");
  failed |= !ni_ok;

  struct hostent *he = gethostbyname("waffle-smoke.test");
  int he_ok = he && he->h_addrtype == AF_INET && he->h_addr_list[0] &&
              memcmp(he->h_addr_list[0], &sin.sin_addr, 4) == 0;
  printf("%s gethostbyname\n", he_ok ? "ok" : "FAIL");
  failed |= !he_ok;

  unsigned char query[512];
  int qlen = res_mkquery(0, "waffle-smoke.test", 1, 1, 0, 0, 0, query, sizeof query);
  char name[256];
  int expanded = qlen > 12 ? dn_expand(query, query + qlen, query + 12, name, sizeof name) : -1;
  int dn_ok = expanded > 0 && strcmp(name, "waffle-smoke.test") == 0;
  printf("%s res_mkquery/dn_expand\n", dn_ok ? "ok" : "FAIL");
  failed |= !dn_ok;
  return failed;
}
EOF
cat > "$work/resolver-stock.c" <<'EOF'
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <sys/socket.h>

int main(void) {
  struct addrinfo *ai = (struct addrinfo *)1;
  errno = 0;
  int rc = getaddrinfo("localhost", "80", NULL, &ai);
  int rc_errno = errno;
  freeaddrinfo(NULL);
  char host[NI_MAXHOST];
  struct sockaddr sa = {0};
  int ni = getnameinfo(&sa, sizeof sa, host, sizeof host, NULL, 0, 0);
  int ok = rc == EAI_SYSTEM && rc_errno == ENOSYS && ai == NULL && ni == EAI_SYSTEM &&
           gethostbyname("localhost") == NULL && h_errno == NO_RECOVERY &&
           getservbyname("http", "tcp") == NULL;
  printf("%s stock resolver stubs\n", ok ? "ok" : "FAIL");
  return !ok;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/resolver-stock.c" -o "$work/resolver-stock.wasm"
refuse_import '^IMPORT=runtime_(proc|fs|net)\.' "$work/resolver-stock.wasm" \
  "a stock guest calling the netdb stubs imported runtime_*"

# The link maps name every function and data section kept from waffle-sockets.o.
if grep -F 'waffle-sockets.o:(' "$work/sockets-unused.map" >&2; then
  echo "FAIL: --gc-sections kept the sections above from waffle-sockets.o in a guest that never calls it" >&2
  exit 1
fi

"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 -Wl,-Map="$work/resolver.map" \
  "$work/resolver.c" "$libdir/waffle-sockets.o" -o "$work/resolver.wasm"
if ! grep -Fq 'waffle-sockets.o:(getaddrinfo)' "$work/resolver.map"; then
  echo "FAIL: the resolver guest's link map does not show getaddrinfo from waffle-sockets.o" >&2
  exit 1
fi
resolver_info=$(inspect_wasm "$work/resolver.wasm")
for spec in \
  "socket:(i32,i32,i32,i32)->(i32)" \
  "sendto:(i32,i32,i32,i32,i32,i32,i32)->(i32)" \
  "${message_imports[@]}"; do
  if ! grep -qx "IMPORT=runtime_net.$spec" <<< "$resolver_info"; then
    echo "FAIL: resolver guest missing runtime_net.$spec import" >&2
    exit 1
  fi
done
if grep -q '^IMPORT=runtime_proc\.' <<< "$resolver_info"; then
  echo "FAIL: resolver guest leaked runtime_proc imports" >&2
  exit 1
fi
# libc.a's stubs are weak, so musl's resolver wins with -lc before the object and with the whole
# archive forced in.
for order in lc-first whole-archive; do
  if [[ "$order" == lc-first ]]; then
    order_inputs=("$work/resolver.c" -lc "$libdir/waffle-sockets.o")
  else
    order_inputs=("$work/resolver.c" -Wl,--whole-archive -lc -Wl,--no-whole-archive "$libdir/waffle-sockets.o")
  fi
  "$clang" --target="$target" --sysroot="$sysroot" -O2 \
    -Wl,--gc-sections -Wl,--max-memory=268435456 -Wl,-Map="$work/resolver-$order.map" \
    "${order_inputs[@]}" -o "$work/resolver-$order.wasm"
  if ! grep -Fq 'waffle-sockets.o:(getaddrinfo)' "$work/resolver-$order.map"; then
    echo "FAIL: the $order resolver link did not take getaddrinfo from waffle-sockets.o" >&2
    exit 1
  fi
done

# 4d. h_errno is one thread-local definition in libc.a, shared by herror there and the resolver in
#     waffle-sockets.o. A stock guest links herror and h_errno with no runtime_net imports. On the
#     threads target, wasm-ld rejects the guest's thread-local access unless h_errno is a TLS
#     symbol, and a second thread starts with its own zero h_errno. Wasmtime no longer runs
#     wasi-threads guests, so with WASMTIME set only the single-threaded probe runs.
cat > "$work/h-errno.c" <<'EOF'
#define _GNU_SOURCE
#include <netdb.h>
#include <stdio.h>
#ifdef _REENTRANT
#include <pthread.h>
static void *worker(void *arg) {
  (void)arg;
  int fresh = h_errno == 0;
  h_errno = TRY_AGAIN;
  return (void *)(long)(fresh && h_errno == TRY_AGAIN);
}
#endif
int main(void) {
  h_errno = HOST_NOT_FOUND;
  herror("h_errno probe");
#ifdef _REENTRANT
  pthread_t thread;
  void *isolated = 0;
  if (pthread_create(&thread, 0, worker, 0) != 0 || pthread_join(thread, &isolated) != 0)
    return 2;
  if (!isolated)
    return 3;
#endif
  return h_errno == HOST_NOT_FOUND ? 0 : 4;
}
EOF
h_errno_flags=()
if [[ "$target" == *-threads ]]; then
  h_errno_flags+=(-pthread)
fi
"$clang" --target="$target" --sysroot="$sysroot" -O2 "${h_errno_flags[@]}" \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/h-errno.c" -o "$work/h-errno.wasm"
refuse_import '^IMPORT=runtime_net\.' "$work/h-errno.wasm" \
  "a stock herror/h_errno guest imported runtime_net"

if [[ -n "${WASMTIME:-}" ]]; then
  wasmtime_flags=()
  if [[ "$target" == *-threads ]]; then
    wasmtime_flags+=(-W threads=y -W shared-memory=y)
  fi
  "$WASMTIME" run "${wasmtime_flags[@]}" -W unknown-imports-trap=y "$work/socket-rights.wasm"
  mkdir "$work/etc"
  printf '127.0.0.1 localhost\n198.51.100.9 waffle-smoke.test\n' > "$work/etc/hosts"
  printf 'waffle-smoke 4242/tcp\n' > "$work/etc/services"
  # The guest never reaches the network, so runtime_net's imports trap if called.
  if ! "$WASMTIME" run "${wasmtime_flags[@]}" -W unknown-imports-trap=y --dir "$work/etc::/etc" \
    "$work/resolver.wasm" > "$work/resolver.out" 2>&1; then
    echo "FAIL: the resolver guest failed under Wasmtime:" >&2
    cat "$work/resolver.out" >&2
    exit 1
  fi
  if ! "$WASMTIME" run "${wasmtime_flags[@]}" "$work/resolver-stock.wasm" > "$work/resolver-stock.out" 2>&1; then
    echo "FAIL: the stock resolver stub guest failed under Wasmtime:" >&2
    cat "$work/resolver-stock.out" >&2
    exit 1
  fi
  if [[ "$target" != *-threads ]]; then
    if ! "$WASMTIME" run "$work/h-errno.wasm" > "$work/h-errno.out" 2>&1; then
      echo "FAIL: the h_errno guest failed under Wasmtime:" >&2
      cat "$work/h-errno.out" >&2
      exit 1
    fi
    if [[ "$(<"$work/h-errno.out")" != "h_errno probe: Host not found" ]]; then
      echo "FAIL: herror printed an unexpected message:" >&2
      cat "$work/h-errno.out" >&2
      exit 1
    fi
  fi
fi

# 5. Signal dispatch export & exact signature hygiene under --gc-sections:
#    - abort-only and raise-only guests must NOT export __waffle_signal_dispatch or import claim_signal;
#    - signal()-only + abort() (without waffle-process.o) MUST export __waffle_signal_dispatch:()->(i32),
#      import claim_signal:(i32)->(i32), and resolve __waffle_abort;
#    - sigaction + sigsuspend + pause + sigsetjmp/siglongjmp MUST carry exact signatures + EH tag.
cat > "$work/abort-only.c" <<'EOF'
#include <stdlib.h>
int main(void) { abort(); }
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/abort-only.c" "$libdir/waffle-process.o" -o "$work/abort-only.wasm"
abort_info=$(inspect_wasm "$work/abort-only.wasm")
if grep -q '^EXPORT=0:__waffle_signal_dispatch' <<< "$abort_info"; then
  echo "FAIL: abort-only command unexpectedly exported __waffle_signal_dispatch" >&2
  exit 1
fi
if grep -q '^IMPORT=runtime_proc\.claim_signal' <<< "$abort_info"; then
  echo "FAIL: abort-only command unexpectedly imported runtime_proc.claim_signal" >&2
  exit 1
fi
# abort() is RAISE then ABORT over runtime_proc.signal: it never touches the
# mask or the action table, so it imports signal and nothing else from the
# signal surface, and libc.a keeps no helper that resets SIGABRT.
if ! grep -qx 'IMPORT=runtime_proc.signal:(i32,i32)->(i32)' <<< "$abort_info"; then
  echo "FAIL: abort-only command does not import runtime_proc.signal:(i32,i32)->(i32)" >&2
  exit 1
fi
if grep -q '^IMPORT=runtime_proc\.signal_mask' <<< "$abort_info"; then
  echo "FAIL: abort-only command unexpectedly imported runtime_proc.signal_mask" >&2
  exit 1
fi
# __waffle_abort must call signal(SIGABRT, RAISE) and then signal(SIGABRT, ABORT):
# the RAISE runs an installed handler before ABORT ends the process. List every
# (signal, mode) pair it passes straight to the runtime_proc.signal import.
readonly sigabrt=6
readonly rp_signal_raise=$(rp_mode RP_SIGNAL_RAISE)
readonly rp_signal_abort=$(rp_mode RP_SIGNAL_ABORT)
if [[ -z "$rp_signal_raise" || -z "$rp_signal_abort" ]]; then
  echo "FAIL: cannot read RP_SIGNAL_RAISE and RP_SIGNAL_ABORT from $modes_header" >&2
  exit 1
fi
signal_import_idx=$(printf '%s\n' "$abort_info" | sed -n 's/^FUNC=__waffle_runtime_signal://p')
if [[ -z "$signal_import_idx" ]]; then
  echo "FAIL: abort-only command has no named runtime_proc.signal import" >&2
  exit 1
fi
abort_disassembly=$("$objdump" --disassemble-symbols=__waffle_abort "$work/abort-only.wasm")
abort_signal_calls=$(awk -F'\t' -v idx="$signal_import_idx" '
  $2 == "i32.const" { first = second; second = $3; consts++; next }
  $2 == "call" && $3 + 0 == idx && consts >= 2 { print first "," second }
  NF >= 2 { consts = 0 }
' <<<"$abort_disassembly")
expected_abort_calls="$sigabrt,$rp_signal_raise
$sigabrt,$rp_signal_abort"
if [[ "$abort_signal_calls" != "$expected_abort_calls" ]]; then
  echo "FAIL: __waffle_abort must call signal(SIGABRT, RAISE) then signal(SIGABRT, ABORT); got:" >&2
  printf '%s\n' "$abort_signal_calls" >&2
  exit 1
fi
# Capture the symbol list on its own so a failing llvm-nm stops the script, and
# search it without a pipe that could end llvm-nm early.
libc_symbols=$("$sdk/bin/llvm-nm" "$libdir/libc.a")
case "$libc_symbols" in
  *__SIG_IGN*|*__SIG_ERR*)
    echo "FAIL: libc.a still defines or references signal sentinel functions" >&2
    exit 1
    ;;
  *__waffle_signal_reset_abort*)
    echo "FAIL: libc.a still defines or references __waffle_signal_reset_abort" >&2
    exit 1
    ;;
esac

cat > "$work/raise-only.c" <<'EOF'
#include <signal.h>
int main(void) { return raise(SIGTERM); }
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/raise-only.c" -o "$work/raise-only.wasm"
raise_info=$(inspect_wasm "$work/raise-only.wasm")
if grep -q '^EXPORT=0:__waffle_signal_dispatch' <<< "$raise_info"; then
  echo "FAIL: raise-only guest unexpectedly exported __waffle_signal_dispatch" >&2
  exit 1
fi
if grep -q '^IMPORT=runtime_proc\.claim_signal' <<< "$raise_info"; then
  echo "FAIL: raise-only guest unexpectedly imported runtime_proc.claim_signal" >&2
  exit 1
fi

cat > "$work/signal-func-only.c" <<'EOF'
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
_Static_assert((uintptr_t)SIG_DFL == 0, "SIG_DFL must be null");
_Static_assert((uintptr_t)SIG_IGN == UINTPTR_MAX - 1, "SIG_IGN must reserve the penultimate index");
_Static_assert((uintptr_t)SIG_ERR == UINTPTR_MAX, "SIG_ERR must reserve the last index");
static void on_sig(int s) { (void)s; }
int main(void) {
  signal(SIGUSR1, on_sig);
  abort();
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/signal-func-only.c" -o "$work/signal-func-only.wasm"
sigfn_info=$(inspect_wasm "$work/signal-func-only.wasm")
if ! grep -qx 'EXPORT=0:__waffle_signal_dispatch:()->(i32)' <<< "$sigfn_info"; then
  echo "FAIL: signal()-only guest missing exact __waffle_signal_dispatch:()->(i32) export" >&2
  exit 1
fi
for spec in "signal:(i32,i32)->(i32)" "signal_mask:(i32,i32,i32)->(i32)" "claim_signal:(i32)->(i32)"; do
  if ! grep -qx "IMPORT=runtime_proc.$spec" <<< "$sigfn_info"; then
    echo "FAIL: signal()-only guest missing runtime_proc.$spec import" >&2
    exit 1
  fi
done
waffle_abort_idx=$(printf '%s\n' "$sigfn_info" | sed -n 's/^FUNC=__waffle_abort://p')
if [[ -z "$waffle_abort_idx" ]]; then
  echo "FAIL: signal()-only guest without waffle-process.o is missing __waffle_abort function" >&2
  exit 1
fi
if ! "$objdump" --disassemble-symbols=abort "$work/signal-func-only.wasm" | grep -E "call[[:space:]]+${waffle_abort_idx}([[:space:]]|$)" >/dev/null; then
  echo "FAIL: signal()-only guest abort() does not call __waffle_abort (index ${waffle_abort_idx})" >&2
  exit 1
fi

cat > "$work/sigaction-used.c" <<'EOF'
#define _POSIX_C_SOURCE 200809L
#include <setjmp.h>
#include <signal.h>
#include <unistd.h>
static sigjmp_buf jb;
static void on_sig(int s) { siglongjmp(jb, s); }
int main(void) {
  struct sigaction sa = {0};
  sa.sa_handler = on_sig;
  sigaction(SIGUSR1, &sa, 0);
  if (sigsetjmp(jb, 1) != 0) return 0;
  sigset_t empty;
  sigemptyset(&empty);
  sigsuspend(&empty);
  return pause();
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false \
  "$work/sigaction-used.c" -lsetjmp -o "$work/sigaction-used.wasm"
sig_info=$(inspect_wasm "$work/sigaction-used.wasm")
if ! grep -qx 'EXPORT=0:__waffle_signal_dispatch:()->(i32)' <<< "$sig_info"; then
  echo "FAIL: sigaction guest missing exact __waffle_signal_dispatch:()->(i32) export" >&2
  exit 1
fi
for spec in \
  "signal:(i32,i32)->(i32)" \
  "signal_mask:(i32,i32,i32)->(i32)" \
  "claim_signal:(i32)->(i32)" \
  "sigsuspend:(i32,i32)->(i32)"; do
  if ! grep -qx "IMPORT=runtime_proc.$spec" <<< "$sig_info"; then
    echo "FAIL: sigaction/sigsuspend guest missing runtime_proc.$spec import" >&2
    exit 1
  fi
done
if ! grep -Eq '^TAGS=[1-9]' <<< "$sig_info"; then
  echo "FAIL: sigsetjmp/siglongjmp guest missing Wasm exception tag" >&2
  exit 1
fi
if grep -q '^IMPORT=runtime_proc\.sigtimedwait:' <<< "$sig_info"; then
  echo "FAIL: sigaction/sigsuspend guest unexpectedly imported runtime_proc.sigtimedwait" >&2
  exit 1
fi

# 5b. Synchronous signal waits (sigtimedwait, sigwaitinfo, sigwait):
#     - sigprocmask-only guest must NOT import runtime_proc.sigtimedwait;
#     - sigtimedwait/sigwaitinfo/sigwait guest compiles with <signal.h> alone,
#       imports runtime_proc.sigtimedwait:(i32,i32,i32,i32)->(i32), does NOT
#       export __waffle_signal_dispatch or import claim_signal, and resolves
#       __waffle_abort;
#     - wrapped-import guest proves validation, siginfo_t mapping, and sigwait
#       EINTR retry + errno preservation under Wasmtime.
cat > "$work/sigprocmask-only.c" <<'EOF'
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
int main(void) {
  sigset_t set, old;
  sigemptyset(&set);
  sigaddset(&set, SIGUSR1);
  return sigprocmask(SIG_BLOCK, &set, &old);
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/sigprocmask-only.c" -o "$work/sigprocmask-only.wasm"
sigmask_info=$(inspect_wasm "$work/sigprocmask-only.wasm")
if ! grep -qx 'IMPORT=runtime_proc.signal_mask:(i32,i32,i32)->(i32)' <<< "$sigmask_info"; then
  echo "FAIL: sigprocmask-only guest missing runtime_proc.signal_mask import" >&2
  exit 1
fi
if grep -q '^IMPORT=runtime_proc\.sigtimedwait:' <<< "$sigmask_info"; then
  echo "FAIL: sigprocmask-only guest unexpectedly imported runtime_proc.sigtimedwait" >&2
  exit 1
fi
if grep -q '^EXPORT=0:__waffle_signal_dispatch' <<< "$sigmask_info"; then
  echo "FAIL: sigprocmask-only guest unexpectedly exported __waffle_signal_dispatch" >&2
  exit 1
fi

cat > "$work/sigtimedwait-used.c" <<'EOF'
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdlib.h>
int main(void) {
  sigset_t set;
  siginfo_t info;
  struct timespec ts = {0, 1000};
  int sig = 0;
  sigemptyset(&set);
  sigaddset(&set, SIGUSR1);
  if (sigtimedwait(&set, &info, &ts) < 0) abort();
  if (sigwaitinfo(&set, &info) < 0) abort();
  return sigwait(&set, &sig);
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/sigtimedwait-used.c" -o "$work/sigtimedwait-used.wasm"
sigwait_info=$(inspect_wasm "$work/sigtimedwait-used.wasm")
if ! grep -qx 'IMPORT=runtime_proc.sigtimedwait:(i32,i32,i32,i32)->(i32)' <<< "$sigwait_info"; then
  echo "FAIL: sigtimedwait/sigwaitinfo/sigwait guest missing runtime_proc.sigtimedwait:(i32,i32,i32,i32)->(i32)" >&2
  exit 1
fi
if grep -q '^EXPORT=0:__waffle_signal_dispatch' <<< "$sigwait_info"; then
  echo "FAIL: sigtimedwait guest unexpectedly exported __waffle_signal_dispatch" >&2
  exit 1
fi
if grep -q '^IMPORT=runtime_proc\.claim_signal' <<< "$sigwait_info"; then
  echo "FAIL: sigtimedwait guest unexpectedly imported runtime_proc.claim_signal" >&2
  exit 1
fi
sigwait_abort_idx=$(printf '%s\n' "$sigwait_info" | sed -n 's/^FUNC=__waffle_abort://p')
if [[ -z "$sigwait_abort_idx" ]]; then
  echo "FAIL: sigtimedwait guest without waffle-process.o is missing __waffle_abort function" >&2
  exit 1
fi

cat > "$work/sigtimedwait-behavior.c" <<'EOF'
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>

struct raw_siginfo {
  int32_t code;
  int32_t pid;
  int32_t status;
  uint32_t val_lo;
  uint32_t val_hi;
  int32_t overrun;
};

struct raw_timespec {
  int64_t tv_sec;
  int32_t tv_nsec;
  int32_t pad;
};

static int host_calls;
static uint64_t seen_set;
static int seen_has_info;
static int seen_has_timeout;
static struct raw_timespec seen_timeout;
static int32_t next_rc;
static int32_t next_signo;
static struct raw_siginfo next_info;
static int eintr_retries;

int32_t __wrap___waffle_runtime_sigtimedwait(
    const uint64_t *set,
    int32_t *out_signo,
    struct raw_siginfo *out_info,
    const struct raw_timespec *timeout) {
  host_calls++;
  seen_set = *set;
  seen_has_info = out_info != NULL;
  seen_has_timeout = timeout != NULL;
  if (timeout) {
    seen_timeout = *timeout;
  }
  if (eintr_retries > 0) {
    eintr_retries--;
    return -EINTR;
  }
  if (next_rc != 0) {
    return next_rc;
  }
  *out_signo = next_signo;
  if (out_info) {
    *out_info = next_info;
  }
  return 0;
}

int main(void) {
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGUSR1);
  sigaddset(&set, SIGUSR2);
  const uint64_t expected_bits =
      (UINT64_C(1) << (SIGUSR1 - 1)) | (UINT64_C(1) << (SIGUSR2 - 1));

  siginfo_t info;
  memset(&info, 0x5a, sizeof info);

  errno = 0;
  assert(sigtimedwait(NULL, &info, NULL) == -1 && errno == EFAULT);
  assert(host_calls == 0);

  struct timespec bad_ts[] = {{-1, 0}, {0, -1}, {0, 1000000000L}};
  for (unsigned i = 0; i < sizeof bad_ts / sizeof bad_ts[0]; i++) {
    errno = 0;
    assert(sigtimedwait(&set, &info, &bad_ts[i]) == -1 && errno == EINVAL);
    assert(host_calls == 0);
  }

  // Zero timeout with NULL info.
  struct timespec zero_ts = {0, 0};
  next_rc = 0;
  next_signo = SIGUSR1;
  assert(sigtimedwait(&set, NULL, &zero_ts) == SIGUSR1);
  assert(host_calls == 1 && seen_set == expected_bits && !seen_has_info &&
         seen_has_timeout && seen_timeout.tv_sec == 0 &&
         seen_timeout.tv_nsec == 0 && seen_timeout.pad == 0);

  // CLD_EXITED mapping with non-zero timeout.
  struct timespec ts = {2, 500000000L};
  next_signo = SIGCHLD;
  next_info = (struct raw_siginfo){
      .code = CLD_EXITED, .pid = 42, .status = 7, .val_lo = 0, .val_hi = 0, .overrun = 0};
  assert(sigtimedwait(&set, &info, &ts) == SIGCHLD);
  assert(seen_has_info && seen_has_timeout && seen_timeout.tv_sec == 2 &&
         seen_timeout.tv_nsec == 500000000 && seen_timeout.pad == 0);
  assert(info.si_signo == SIGCHLD && info.si_code == CLD_EXITED &&
         info.si_pid == 42 && info.si_status == 7);

  // SI_TIMER mapping.
  next_signo = SIGALRM;
  next_info = (struct raw_siginfo){
      .code = SI_TIMER, .pid = 9, .status = 0, .val_lo = 1234, .val_hi = 0, .overrun = 3};
  assert(sigtimedwait(&set, &info, NULL) == SIGALRM);
  assert(seen_has_info && !seen_has_timeout);
  assert(info.si_signo == SIGALRM && info.si_code == SI_TIMER &&
         info.si_timerid == 9 && info.si_overrun == 3 && info.si_int == 1234);

  // sigwaitinfo delegates with timeout == NULL and maps SI_QUEUE.
  next_signo = SIGUSR2;
  next_info = (struct raw_siginfo){
      .code = SI_QUEUE, .pid = 55, .status = 0, .val_lo = 999, .val_hi = 0, .overrun = 0};
  assert(sigwaitinfo(&set, &info) == SIGUSR2);
  assert(seen_has_info && !seen_has_timeout);
  assert(info.si_signo == SIGUSR2 && info.si_code == SI_QUEUE &&
         info.si_pid == 55 && info.si_int == 999);

  // Error return leaves caller's siginfo_t untouched.
  memset(&info, 0x33, sizeof info);
  next_rc = -EAGAIN;
  errno = 0;
  assert(sigtimedwait(&set, &info, &zero_ts) == -1 && errno == EAGAIN);
  for (size_t i = 0; i < sizeof info; i++) {
    assert(((const unsigned char *)&info)[i] == 0x33);
  }

  // sigwait validates pointers without modifying errno.
  int sig = -1;
  errno = ERANGE;
  host_calls = 0;
  assert(sigwait(NULL, &sig) == EINVAL && errno == ERANGE && host_calls == 0);
  assert(sigwait(&set, NULL) == EINVAL && errno == ERANGE && host_calls == 0);

  // sigwait retries on EINTR and preserves errno.
  next_rc = 0;
  next_signo = SIGUSR2;
  eintr_retries = 2;
  errno = ERANGE;
  assert(sigwait(&set, &sig) == 0 && sig == SIGUSR2 && errno == ERANGE);
  assert(host_calls == 3 && !seen_has_info && !seen_has_timeout);

  // sigwait returns positive errno on non-EINTR failure without modifying errno.
  next_rc = -ENOSYS;
  sig = -1;
  errno = ERANGE;
  assert(sigwait(&set, &sig) == ENOSYS && sig == -1 && errno == ERANGE);
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -Wl,--gc-sections -Wl,--wrap=__waffle_runtime_sigtimedwait -Wl,--max-memory=268435456 \
  "$work/sigtimedwait-behavior.c" -o "$work/sigtimedwait-behavior.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  "$WASMTIME" run "${wasmtime_flags[@]}" -W unknown-imports-trap=y \
    "$work/sigtimedwait-behavior.wasm"
fi

# 6. Process wait/waitpid/waitid/posix_spawn guest: exact waitid and spawn imports, and none of
#    the calls that asked for the child's job, its start or the working directory.
cat > "$work/wait-spawn.c" <<'EOF'
#define _POSIX_C_SOURCE 200809L
#include <spawn.h>
#include <sys/wait.h>
int main(void) {
  pid_t pid = 0;
  char *argv[] = {"/bin/true", 0};
  char *envp[] = {0};
  (void)posix_spawn(&pid, "/bin/true", 0, 0, argv, envp);
  siginfo_t si;
  (void)waitid(P_PID, (id_t)pid, &si, WEXITED | WNOWAIT);
  int st = 0;
  (void)waitpid(-1, &st, WNOHANG);
  (void)wait(&st);
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/wait-spawn.c" "$libdir/waffle-process.o" -o "$work/wait-spawn.wasm"
wait_info=$(inspect_wasm "$work/wait-spawn.wasm")
for spec in \
  "waitid:(i32,i32,i32,i32)->(i32)" \
  "spawn:(i32,i32)->(i32)"; do
  if ! grep -qx "IMPORT=runtime_proc.$spec" <<< "$wait_info"; then
    echo "FAIL: wait/spawn guest missing runtime_proc.$spec import" >&2
    exit 1
  fi
done
if grep -Eq '^IMPORT=runtime_(proc\.(wait|wait_pid|job_of|poll|start_status|release_start_status)|fs\.(getcwd|cwd_route)):' \
    <<< "$wait_info"; then
  echo "FAIL: wait/spawn guest asked the kernel for more than spawn and waitid" >&2
  exit 1
fi

# The record of posix_spawn and posix_spawnp, field by field.
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror \
  -I "$repo_root/libc-bottom-half/headers/private" -Wl,--wrap=__waffle_rp_spawn \
  -Wl,--max-memory=268435456 "$repo_root/scripts/spawn-path.c" \
  "$libdir/waffle-process.o" -o "$work/spawn-path.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  "$WASMTIME" run "${wasmtime_flags[@]}" -W unknown-imports-trap=y \
    "$work/spawn-path.wasm" > "$work/spawn-path.out"
  diff -u <(echo 'spawn path ok') "$work/spawn-path.out"
fi

source "$repo_root/scripts/exec-path.sh"

# 6b. <spawn.h> defines a scheduler flag only with the calls that set it. CPython's
#     parse_posix_spawn_flags (Modules/posixmodule.c) calls posix_spawnattr_setschedpolicy and
#     posix_spawnattr_setschedparam whenever POSIX_SPAWN_SETSCHEDULER is defined, and reports
#     the scheduler option as unsupported otherwise. Waffle's posix_spawn has no scheduler, so
#     the guest must compile, link and take the unsupported branch.
cat > "$work/spawn-sched.c" <<'EOF'
#include <errno.h>
#include <sched.h>
#include <spawn.h>

static int apply_scheduler(posix_spawnattr_t *attrp, int policy, int priority) {
#ifdef POSIX_SPAWN_SETSCHEDULER
  struct sched_param param = {.sched_priority = priority};
  short flags = 0;
  int err = posix_spawnattr_getflags(attrp, &flags);
  if (!err)
    err = posix_spawnattr_setschedpolicy(attrp, policy);
  if (!err)
    err = posix_spawnattr_setschedparam(attrp, &param);
  if (!err)
    err = posix_spawnattr_setflags(attrp, flags | POSIX_SPAWN_SETSCHEDULER);
  return err;
#else
  (void)attrp;
  (void)policy;
  (void)priority;
  return ENOTSUP;
#endif
}

static int apply_schedparam(posix_spawnattr_t *attrp, int priority) {
#ifdef POSIX_SPAWN_SETSCHEDPARAM
  struct sched_param param = {.sched_priority = priority};
  short flags = 0;
  int err = posix_spawnattr_getflags(attrp, &flags);
  if (!err)
    err = posix_spawnattr_setschedparam(attrp, &param);
  if (!err)
    err = posix_spawnattr_setflags(attrp, flags | POSIX_SPAWN_SETSCHEDPARAM);
  return err;
#else
  (void)attrp;
  (void)priority;
  return ENOTSUP;
#endif
}

int main(void) {
  posix_spawnattr_t attr;
  if (posix_spawnattr_init(&attr) != 0)
    return 1;
  int sched_err = apply_scheduler(&attr, 0, 0);
  int param_err = apply_schedparam(&attr, 0);
  posix_spawnattr_destroy(&attr);
  return sched_err == ENOTSUP && param_err == ENOTSUP ? 0 : 2;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -D_GNU_SOURCE -Wall -Werror \
  -Wl,--max-memory=268435456 \
  "$work/spawn-sched.c" -o "$work/spawn-sched.wasm"

# 7. Timers guest: exact 7 runtime_proc timer import signatures.
cat > "$work/timers.c" <<'EOF'
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
int main(void) {
  (void)alarm(1);
  struct itimerval it = {{0, 0}, {0, 1000}};
  struct itimerval old = {{0, 0}, {0, 0}};
  (void)setitimer(ITIMER_REAL, &it, &old);
  (void)getitimer(ITIMER_REAL, &old);
  timer_t tid = 0;
  struct sigevent sev = {0};
  sev.sigev_notify = SIGEV_SIGNAL;
  sev.sigev_signo = SIGALRM;
  sev.sigev_value.sival_int = 7;
  (void)timer_create(CLOCK_MONOTONIC, &sev, &tid);
  struct itimerspec its = {{0, 0}, {0, 1000}};
  struct itimerspec oits = {{0, 0}, {0, 0}};
  (void)timer_settime(tid, 0, &its, &oits);
  (void)timer_gettime(tid, &oits);
  (void)timer_getoverrun(tid);
  (void)timer_delete(tid);
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/timers.c" -o "$work/timers.wasm"
timers_info=$(inspect_wasm "$work/timers.wasm")
for spec in \
  "itimer_get:(i32,i32)->(i32)" \
  "itimer_set:(i32,i32,i32)->(i32)" \
  "timer_create:(i32,i32,i32,i32,i32,i32)->(i32)" \
  "timer_settime:(i32,i32,i32,i32)->(i32)" \
  "timer_gettime:(i32,i32)->(i32)" \
  "timer_getoverrun:(i32)->(i32)" \
  "timer_delete:(i32)->(i32)"; do
  if ! grep -qx "IMPORT=runtime_proc.$spec" <<< "$timers_info"; then
    echo "FAIL: timers guest missing runtime_proc.$spec import" >&2
    exit 1
  fi
done

# 8. Sleep-only guest linked with waffle-process.o + --gc-sections: imports exact
#    runtime_proc.clock_nanosleep and zero timer imports.
cat > "$work/sleep-only.c" <<'EOF'
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include <unistd.h>
int main(void) {
  struct timespec req = {0, 1000};
  struct timespec rem = {0, 0};
  (void)clock_nanosleep(CLOCK_MONOTONIC, 0, &req, &rem);
  (void)nanosleep(&req, &rem);
  (void)sleep(0);
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/sleep-only.c" "$libdir/waffle-process.o" -o "$work/sleep-process.wasm"
sleep_proc_info=$(inspect_wasm "$work/sleep-process.wasm")
if grep -Fq 'IMPORT=runtime_fs.' <<< "$sleep_proc_info"; then
  echo "FAIL: sleep-only process guest retained unused filesystem hooks" >&2
  exit 1
fi
if ! grep -qx 'IMPORT=runtime_proc.clock_nanosleep:(i32,i32,i32,i32)->(i32)' <<< "$sleep_proc_info"; then
  echo "FAIL: sleep-only process guest missing runtime_proc.clock_nanosleep import" >&2
  exit 1
fi
sleep_rp_imports=$(printf '%s\n' "$sleep_proc_info" | grep '^IMPORT=runtime_proc\.' || true)
if [[ "$sleep_rp_imports" != "IMPORT=runtime_proc.clock_nanosleep:(i32,i32,i32,i32)->(i32)" ]]; then
  echo "FAIL: sleep-only process guest imported unexpected runtime_proc functions: $sleep_rp_imports" >&2
  exit 1
fi

# 9. Stock WASI sleep guest (without waffle-process.o): uses poll_oneoff, zero runtime_proc imports.
"$clang" --target="$target" --sysroot="$sysroot" -O2 \
  -Wl,--gc-sections -Wl,--max-memory=268435456 \
  "$work/sleep-only.c" -o "$work/sleep-stock.wasm"
sleep_stock_info=$(inspect_wasm "$work/sleep-stock.wasm")
if ! grep -qx 'IMPORT=wasi_snapshot_preview1.poll_oneoff:(i32,i32,i32,i32)->(i32)' <<< "$sleep_stock_info"; then
  echo "FAIL: stock WASI sleep guest missing wasi_snapshot_preview1.poll_oneoff import" >&2
  exit 1
fi
if grep -q '^IMPORT=runtime_proc\.' <<< "$sleep_stock_info"; then
  echo "FAIL: stock WASI sleep guest unexpectedly imported runtime_proc.*" >&2
  exit 1
fi

(source "$repo_root/scripts/pthread-exit.sh")

# 10. Threads target only: a pthread + sigaction guest imports wasi.thread-spawn, exports
# wasi_thread_start, and serializes sigaction() with a real atomic lock (I11 on shared memory).
if [[ "$target" == "wasm32-wasip1-threads" ]]; then
  cat > "$work/threads.c" <<'EOF'
#include <pthread.h>
#include <signal.h>
static void on_usr1(int sig) { (void)sig; }
static void *worker(void *arg) {
  struct sigaction sa = {0};
  sa.sa_handler = on_usr1;
  sigaction(SIGUSR1, &sa, 0);
  return arg;
}
int main(void) {
  pthread_t t;
  if (pthread_create(&t, 0, worker, 0) != 0) return 1;
  return pthread_join(t, 0);
}
EOF
  "$clang" --target="$target" --sysroot="$sysroot" -O2 -pthread \
    -Wl,--max-memory=268435456 "$work/threads.c" "$libdir/waffle-process.o" \
    -o "$work/threads.wasm"
  threads_info=$(inspect_wasm "$work/threads.wasm")
  if ! grep -qx 'IMPORT=wasi.thread-spawn:(i32)->(i32)' <<< "$threads_info"; then
    echo "FAIL: threads guest missing wasi.thread-spawn import" >&2
    exit 1
  fi
  if ! grep -qx 'EXPORT=0:wasi_thread_start:(i32,i32)->()' <<< "$threads_info"; then
    echo "FAIL: threads guest missing wasi_thread_start export" >&2
    exit 1
  fi
  if ! grep -q '^EXPORT=0:__waffle_signal_dispatch' <<< "$threads_info"; then
    echo "FAIL: threads guest linking sigaction() missing __waffle_signal_dispatch export" >&2
    exit 1
  fi
  if ! "$objdump" --disassemble-symbols=__sigaction "$work/threads.wasm" | grep 'memory.atomic.wait32' >/dev/null; then
    echo "FAIL: threads guest sigaction() does not take an atomic lock" >&2
    exit 1
  fi
fi

# 10b. Fork handlers. pthread_atfork is in libc.a, and waffle-continuation-fork.o's fork() runs
#      its three passes. This guest drives them directly: __fork_prepare runs prepare handlers
#      newest first, __fork_unlock releases the registry, and __fork_complete runs parent or
#      child handlers oldest first, up to the newest entry prepare covered. A nonlocal jump out
#      of fork() between or during the passes leaves the next fork() with the same handlers in
#      the same order, and a registration made after prepare is not run by that fork(). The
#      threads target locks only the snapshot while preparing, so an escape cannot
#      strand the registry. The arena is locked separately after prepare returns.
fork_handler_flags=(-mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false)
if [[ "$target" == *-threads ]]; then
  fork_handler_flags+=(-pthread)
fi
cat > "$work/fork-handlers.c" <<'EOF'
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

struct __atfork_funcs;
const struct __atfork_funcs *__fork_prepare(void);
#ifdef __wasm_atomics__
void __fork_lock(void);
#endif
void __fork_unlock(void);
void __fork_complete(const struct __atfork_funcs *newest, int child);

enum { FORK_PARENT = 0, FORK_CHILD = 1 };

static char trace[64];
static size_t trace_len;
static jmp_buf escape;
static int escape_from;

static void record(char pass, int handler) {
  if (trace_len + 2 >= sizeof trace)
    return;
  trace[trace_len++] = pass;
  trace[trace_len++] = (char)('0' + handler);
  trace[trace_len] = '\0';
}

#define HANDLER(n)                                                             \
  static void prepare##n(void) {                                               \
    record('P', n);                                                            \
    if (escape_from == n)                                                      \
      longjmp(escape, 1);                                                      \
  }                                                                            \
  static void parent##n(void) { record('A', n); }                              \
  static void child##n(void) { record('C', n); }
HANDLER(1)
HANDLER(2)
HANDLER(3)
HANDLER(4)

static int expect(const char *step, const char *want) {
  int ok = strcmp(trace, want) == 0;
  printf("%s %s: %s (want %s)\n", ok ? "ok" : "FAIL", step, trace, want);
  trace_len = 0;
  trace[0] = '\0';
  return !ok;
}

static void fork_passes(int who) {
  const struct __atfork_funcs *newest = __fork_prepare();
#ifdef __wasm_atomics__
  __fork_lock();
#endif
  __fork_unlock();
  __fork_complete(newest, who);
}

static int fork_cycle(const char *step, const char *parent, const char *child) {
  fork_passes(FORK_PARENT);
  int failed = expect(step, parent);
  fork_passes(FORK_CHILD);
  return failed | expect(step, child);
}

int main(void) {
  int failed = fork_cycle("fork with no handlers", "", "");
  if (pthread_atfork(prepare1, parent1, child1) != 0 ||
      pthread_atfork(prepare2, parent2, child2) != 0 ||
      pthread_atfork(prepare3, parent3, child3) != 0)
    return 2;
  failed |= fork_cycle("fork", "P3P2P1A1A2A3", "P3P2P1C1C2C3");

  /* A signal handler jumps out of fork() between prepare and completion. */
  if (!setjmp(escape)) {
    (void)__fork_prepare();
    longjmp(escape, 1);
  }
  failed |= expect("escape after prepare", "P3P2P1");
  failed |= fork_cycle("fork after escape", "P3P2P1A1A2A3", "P3P2P1C1C2C3");

  /* The oldest prepare handler jumps out of fork() before the pass ends. */
  escape_from = 1;
  if (!setjmp(escape))
    (void)__fork_prepare();
  escape_from = 0;
  failed |= expect("escape during prepare", "P3P2P1");
  failed |= fork_cycle("fork after escape during prepare", "P3P2P1A1A2A3", "P3P2P1C1C2C3");

  /* A registration after the prepare pass waits for the next fork(). */
  const struct __atfork_funcs *newest = __fork_prepare();
#ifdef __wasm_atomics__
  __fork_lock();
#endif
  __fork_unlock();
  if (pthread_atfork(prepare4, parent4, child4) != 0)
    return 2;
  __fork_complete(newest, FORK_PARENT);
  failed |= expect("registration during fork", "P3P2P1A1A2A3");
  failed |= fork_cycle("fork after registration", "P4P3P2P1A1A2A3A4", "P4P3P2P1C1C2C3C4");
  return failed;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${fork_handler_flags[@]}" \
  -Wl,--max-memory=268435456 \
  -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false \
  "$work/fork-handlers.c" -lsetjmp -o "$work/fork-handlers.wasm"
# The threaded snapshot must be atomic and free of registry locks before
# signal deferral. Only the arena release takes the mutex unlock path.
fork_handler_info=$(inspect_wasm "$work/fork-handlers.wasm")
lock_idx=$(printf '%s\n' "$fork_handler_info" | sed -nE 's/^FUNC=(_+)?pthread_mutex_lock://p')
unlock_idx=$(printf '%s\n' "$fork_handler_info" | sed -nE 's/^FUNC=(_+)?pthread_mutex_unlock://p')
fork_pass_locks() {
  "$objdump" --disassemble-symbols="$1" "$work/fork-handlers.wasm" |
    awk -F'\t' -v lock="${lock_idx:--1}" -v unlock="${unlock_idx:--1}" '
      $2 == "i32.atomic.load" { printf "snapshot " }
      $2 == "call" && $3 + 0 == lock { printf "lock " }
      $2 == "call" && $3 + 0 == unlock { printf "unlock " }
    '
}
fork_handler_locks="$(fork_pass_locks __fork_prepare)/$(fork_pass_locks __fork_unlock)/$(fork_pass_locks __fork_complete)"
expected_locks="//"
if [[ "$target" == *-threads ]]; then
  expected_locks="snapshot /unlock /"
fi
if [[ "$fork_handler_locks" != "$expected_locks" ]]; then
  echo "FAIL: prepare/unlock/complete call [${fork_handler_locks}], expected [${expected_locks}]" >&2
  exit 1
fi
if [[ -n "${WASMTIME:-}" ]]; then
  fork_handler_wasmtime=(-W exceptions=y)
  if [[ "$target" == *-threads ]]; then
    fork_handler_wasmtime+=(-W threads=y -W shared-memory=y)
  fi
  if ! "$WASMTIME" run "${fork_handler_wasmtime[@]}" "$work/fork-handlers.wasm" \
    > "$work/fork-handlers.out" 2>&1; then
    echo "FAIL: fork handlers ran out of order:" >&2
    cat "$work/fork-handlers.out" >&2
    exit 1
  fi
fi

# 10c. Real secondary return and creation exclusion with scripted host outcomes.
if [[ "$target" == *-threads ]]; then
  source "$repo_root/scripts/threaded-fork.sh"
  source "$repo_root/scripts/sem-eintr.sh"
  source "$repo_root/scripts/malloc-lock.sh"
fi

# 10d. Entry shapes (0-arg, 2-arg, 3-arg with waffle-main-envp.o, reactor) under plain and LTO,
#      --gc-sections environ isolation for 2-arg main, continuation-only vfork(), and wait3()/wait4().
shell_flags=()
if [[ "$target" == *-threads ]]; then
  shell_flags+=(-pthread)
fi
cat > "$work/entry-void.c" <<'EOF'
int main(void) { return 0; }
EOF
cat > "$work/entry-argv.c" <<'EOF'
int main(int argc, char *argv[]) {
  return argc >= 1 && argv != 0 && argv[0] != 0 ? 0 : 1;
}
EOF
cat > "$work/entry-envp.c" <<'EOF'
#include <assert.h>
#include <string.h>

extern char **environ;

int main(int argc, char *argv[], char *envp[]) {
  assert(argc == 3);
  assert(strcmp(argv[1], "alpha") == 0);
  assert(strcmp(argv[2], "beta") == 0);
  assert(argv[3] == NULL);
  assert(envp != NULL && envp == environ);
  int found = 0;
  for (char **p = envp; *p != NULL; p++) {
    if (strcmp(*p, "WAFFLE_ENVP_TEST=ok") == 0) {
      found = 1;
      break;
    }
  }
  assert(found == 1);
  return 0;
}
EOF
cat > "$work/entry-reactor.c" <<'EOF'
__attribute__((export_name("ping")))
int ping(int x) { return x + 1; }
EOF

shell_wasmtime=()
if [[ "$target" == *-threads ]]; then
  shell_wasmtime+=(-W threads=y -W shared-memory=y)
fi

for opt in plain lto; do
  opt_flags=(-O2)
  if [[ "$opt" == lto ]]; then
    opt_flags+=(-flto)
  fi
  "$clang" --target="$target" --sysroot="$sysroot" "${opt_flags[@]}" "${shell_flags[@]}" \
    -Wall -Werror -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
    "$work/entry-void.c" "$libdir/waffle-process.o" -o "$work/entry-void-$opt.wasm"

  "$clang" --target="$target" --sysroot="$sysroot" "${opt_flags[@]}" "${shell_flags[@]}" \
    -Wall -Werror -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
    "$work/entry-argv.c" -o "$work/entry-argv-$opt.wasm"
  argv_info=$(inspect_wasm "$work/entry-argv-$opt.wasm")
  if grep -Eq '^IMPORT=wasi_snapshot_preview1\.environ_(sizes_)?get:' <<< "$argv_info"; then
    echo "FAIL: stock 2-arg main ($opt) unexpectedly imported environ_* under --gc-sections" >&2
    exit 1
  fi

  "$clang" --target="$target" --sysroot="$sysroot" "${opt_flags[@]}" "${shell_flags[@]}" \
    -Wall -Werror -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
    "$work/entry-envp.c" "$libdir/waffle-main-envp.o" -o "$work/entry-envp-$opt.wasm"
  "$clang" --target="$target" --sysroot="$sysroot" "${opt_flags[@]}" "${shell_flags[@]}" \
    -Wall -Werror -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
    "$work/entry-envp.c" "$libdir/waffle-process.o" "$libdir/waffle-main-envp.o" \
    -o "$work/entry-envp-proc-$opt.wasm"

  "$clang" --target="$target" --sysroot="$sysroot" "${opt_flags[@]}" "${shell_flags[@]}" \
    -mexec-model=reactor -Wall -Werror -Wl,--gc-sections -Wl,--fatal-warnings \
    -Wl,--max-memory=268435456 "$work/entry-reactor.c" -o "$work/entry-reactor-$opt.wasm"

  if [[ -n "${WASMTIME:-}" ]]; then
    "$WASMTIME" run "${shell_wasmtime[@]}" "$work/entry-argv-$opt.wasm"
    "$WASMTIME" run "${shell_wasmtime[@]}" --env WAFFLE_ENVP_TEST=ok \
      "$work/entry-envp-$opt.wasm" alpha beta
  fi
done

# Continuation-only vfork(): declared and defined solely in the continuation profile.
cat > "$work/continuation-vfork.c" <<'EOF'
#define _GNU_SOURCE
#include <sys/wait.h>
#include <unistd.h>
#ifdef vfork
#error "vfork must be a function in the continuation profile"
#endif
int main(void) {
  pid_t pid = vfork();
  if (pid == 0) _exit(0);
  int st = 0;
  return pid < 0 || waitpid(pid, &st, 0) != pid;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
  -D_WAFFLE_CONTINUATION_FORK -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
  "$work/continuation-vfork.c" "$libdir/waffle-process.o" "$libdir/waffle-continuation-fork.o" \
  -o "$work/continuation-vfork.wasm"
vfork_info=$(inspect_wasm "$work/continuation-vfork.wasm")
for spec in \
  "runtime_proc.fork_reserve:()->(i32)" \
  "runtime_proc.fork_resume:()->(i32)" \
  "wafflify.suspend:(i32,i32)->(i32)"; do
  if ! grep -qx "IMPORT=$spec" <<< "$vfork_info"; then
    echo "FAIL: continuation vfork guest missing $spec import" >&2
    exit 1
  fi
done

cat > "$work/vfork-decl-check.c" <<'EOF'
#define _GNU_SOURCE
#include <unistd.h>
int check_vfork(void) { return (int)vfork(); }
EOF
if "$clang" --target="$target" --sysroot="$sysroot" "${shell_flags[@]}" \
  -Werror=implicit-function-declaration -fsyntax-only "$work/vfork-decl-check.c" 2>/dev/null; then
  echo "FAIL: stock <unistd.h> unexpectedly declared vfork()" >&2
  exit 1
fi
if "$clang" --target="$target" --sysroot="$sysroot" "${shell_flags[@]}" \
  -D_WAFFLE_FORK_PROFILE -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false \
  -Werror=implicit-function-declaration -fsyntax-only "$work/vfork-decl-check.c" 2>/dev/null; then
  echo "FAIL: Phase 1 _WAFFLE_FORK_PROFILE <unistd.h> unexpectedly declared vfork()" >&2
  exit 1
fi
cat > "$work/vfork-probe.c" <<'EOF'
char vfork(void);
int main(void) { return vfork(); }
EOF
if "$clang" --target="$target" --sysroot="$sysroot" -O2 "${shell_flags[@]}" \
  "$work/vfork-probe.c" -o "$work/vfork-probe-stock.wasm" 2> "$work/vfork-probe-stock.err"; then
  echo "FAIL: stock link unexpectedly resolved vfork()" >&2
  exit 1
fi
if ! grep -q 'undefined symbol: vfork$' "$work/vfork-probe-stock.err"; then
  echo "FAIL: stock vfork() probe failed for another reason:" >&2
  cat "$work/vfork-probe-stock.err" >&2
  exit 1
fi
if "$clang" --target="$target" --sysroot="$sysroot" -O2 "${shell_flags[@]}" \
  -mllvm -wasm-enable-sjlj -mllvm -wasm-use-legacy-eh=false \
  -Wl,-mllvm,-wasm-enable-sjlj -Wl,-mllvm,-wasm-use-legacy-eh=false \
  "$work/vfork-probe.c" "$libdir/waffle-process.o" "$libdir/waffle-fork.o" -lsetjmp \
  -o "$work/vfork-probe-phase1.wasm" 2> "$work/vfork-probe-phase1.err"; then
  echo "FAIL: Phase 1 waffle-fork.o unexpectedly resolved vfork()" >&2
  exit 1
fi
if ! grep -q 'undefined symbol: vfork$' "$work/vfork-probe-phase1.err"; then
  echo "FAIL: Phase 1 vfork() probe failed for another reason:" >&2
  cat "$work/vfork-probe-phase1.err" >&2
  exit 1
fi

# wait3()/wait4(): header include order independence and waffle-process.o linkage.
for order in alone wait-first resource-first; do
  wait_headers='#include <sys/wait.h>'
  wait_defs=()
  if [[ "$order" == wait-first ]]; then
    wait_headers=$'#include <sys/wait.h>\n#include <sys/resource.h>'
    wait_defs=(-D_WASI_EMULATED_PROCESS_CLOCKS)
  elif [[ "$order" == resource-first ]]; then
    wait_headers=$'#include <sys/resource.h>\n#include <sys/wait.h>'
    wait_defs=(-D_WASI_EMULATED_PROCESS_CLOCKS)
  fi
  cat > "$work/wait34-$order.c" <<EOF
#define _GNU_SOURCE
$wait_headers
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <string.h>

static void assert_filled(const struct rusage *u, unsigned char byte) {
  const unsigned char *p = (const unsigned char *)u;
  for (size_t i = 0; i < sizeof *u; i++) {
    assert(p[i] == byte);
  }
}

int main(void) {
  int status = 0;
  struct rusage usage;
  memset(&usage, 0x5a, sizeof usage);
  errno = 0;
  assert(wait4(1, &status, ~0, &usage) == -1 && errno == EINVAL);
  assert_filled(&usage, 0x5a);
  errno = 0;
  assert(wait3(&status, ~0, &usage) == -1 && errno == EINVAL);
  assert_filled(&usage, 0x5a);
  errno = 0;
  assert(wait4(INT_MIN, &status, 0, &usage) == -1 && errno == ECHILD);
  assert_filled(&usage, 0x5a);
  errno = 0;
  assert(wait4(INT_MIN, &status, 0, NULL) == -1 && errno == ECHILD);
  return 0;
}
EOF
  "$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
    "${wait_defs[@]}" -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
    "$work/wait34-$order.c" "$libdir/waffle-process.o" -o "$work/wait34-$order.wasm"
  wait_info=$(inspect_wasm "$work/wait34-$order.wasm")
  if ! grep -Fq 'IMPORT=runtime_proc.waitid:' <<< "$wait_info"; then
    echo "FAIL: wait3/wait4 ($order) missing runtime_proc.waitid import" >&2
    exit 1
  fi
  if [[ -n "${WASMTIME:-}" ]]; then
    "$WASMTIME" run "${shell_wasmtime[@]}" -W unknown-imports-trap=y "$work/wait34-$order.wasm"
  fi
done

# The time that wait3() and wait4() tell.
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
  -D_WASI_EMULATED_PROCESS_CLOCKS -Wl,--wrap=__waffle_rp_waitid -Wl,--fatal-warnings \
  -Wl,--max-memory=268435456 "$repo_root/scripts/wait-usage.c" "$libdir/waffle-process.o" \
  -o "$work/wait-usage.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  diff -u <(echo 'wait_usage ok') \
    <("$WASMTIME" run "${shell_wasmtime[@]}" -W unknown-imports-trap=y "$work/wait-usage.wasm")
fi

# Which ownership changes succeed, when the kernel reports owners and in a plain link.
chown_test() {
  "$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
    -I"$repo_root/libc-bottom-half/headers/private" -Wl,--fatal-warnings \
    -Wl,--max-memory=268435456 "$repo_root/scripts/chown.c" "$@" -o "$work/chown.wasm"
  if [[ -z "${WASMTIME:-}" ]]; then return; fi
  rm -rf "$work/chown-root"
  mkdir "$work/chown-root"
  diff -u <(echo 'chown ok') \
    <("$WASMTIME" run "${shell_wasmtime[@]}" -W unknown-imports-trap=y \
        --dir "$work/chown-root::/" "$work/chown.wasm")
}
chown_test
chown_test -DKERNEL_OWNERS "$libdir/waffle-process.o" \
  -Wl,--wrap=__waffle_runtime_fs_fd_filestat_ext,--wrap=__waffle_runtime_fs_path_filestat_ext

# 10e. PID 1 boot syscalls: sync(2), reboot(2), and kill(-1, sig).
#      - Stock sync() compiles with <unistd.h>, imports zero runtime_*, and runs cleanly.
#      - Profile consumer calling sync(), reboot(), and kill(-1, SIGTERM/0) imports exact
#        runtime_fs.sync, runtime_proc.reboot, and runtime_proc.kill.
#      - Unused profile links omit runtime_fs.sync and runtime_proc.reboot.
#      - Wrapped-import guest proves argument forwarding, signal validation, errno mapping,
#        kill(-1, 0) routing to runtime_proc.kill (never probe_process), and borrowed
#        fork-child EPERM rejection under Wasmtime.
cat > "$work/sync-stock.c" <<'EOF'
#include <unistd.h>
int main(void) {
  sync();
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
  -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
  "$work/sync-stock.c" -o "$work/sync-stock.wasm"
sync_stock_info=$(inspect_wasm "$work/sync-stock.wasm")
if grep -Eq '^IMPORT=runtime_' <<< "$sync_stock_info"; then
  echo "FAIL: stock sync() guest unexpectedly imported runtime_*" >&2
  exit 1
fi
if [[ -n "${WASMTIME:-}" ]]; then
  "$WASMTIME" run "${shell_wasmtime[@]}" "$work/sync-stock.wasm"
fi

cat > "$work/pid1-syscalls-imports.c" <<'EOF'
#include <signal.h>
#include <sys/reboot.h>
#include <unistd.h>
int main(void) {
  sync();
  if (reboot(RB_POWER_OFF) < 0) return 1;
  if (reboot(RB_AUTOBOOT) < 0) return 2;
  if (reboot(RB_HALT_SYSTEM) < 0) return 3;
  if (kill(-1, SIGTERM) < 0) return 4;
  if (kill(-1, 0) < 0) return 5;
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
  -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
  "$work/pid1-syscalls-imports.c" "$libdir/waffle-process.o" -o "$work/pid1-syscalls-imports.wasm"
pid1_imports_info=$(inspect_wasm "$work/pid1-syscalls-imports.wasm")
for expected_import in \
  'IMPORT=runtime_fs.sync:()->(i32)' \
  'IMPORT=runtime_proc.reboot:(i32)->(i32)' \
  'IMPORT=runtime_proc.kill:(i32,i32)->(i32)'; do
  if ! grep -Fxq "$expected_import" <<< "$pid1_imports_info"; then
    echo "FAIL: pid1 syscalls guest missing $expected_import" >&2
    printf '%s\n' "$pid1_imports_info" >&2
    exit 1
  fi
done
if grep -Eq '^IMPORT=(runtime_fs\.sync|runtime_proc\.reboot):' <<< "$profile_info"; then
  echo "FAIL: unused profile guest retained runtime_fs.sync or runtime_proc.reboot" >&2
  exit 1
fi

cat > "$work/pid1-syscalls-behavior.c" <<'EOF'
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <sys/reboot.h>
#include <unistd.h>

static int fake_fork_child;
static int sync_calls;
static int reboot_calls;
static int32_t last_reboot_cmd;
static int32_t next_reboot_rc;
static int kill_calls;
static int32_t last_kill_pid;
static int32_t last_kill_sig;
static int32_t next_kill_rc;
static int probe_calls;

int __waffle_fork_is_child(void) { return fake_fork_child; }

uint32_t __wrap___waffle_runtime_fs_sync(void) {
  sync_calls++;
  return 0;
}

int32_t __wrap___waffle_rp_reboot(int32_t cmd) {
  reboot_calls++;
  last_reboot_cmd = cmd;
  return next_reboot_rc;
}

int32_t __wrap___waffle_rp_kill(int32_t pid, int32_t sig) {
  kill_calls++;
  last_kill_pid = pid;
  last_kill_sig = sig;
  return next_kill_rc;
}

int32_t __wrap___waffle_rp_probe_process(int32_t pid) {
  (void)pid;
  probe_calls++;
  return 0;
}

int32_t __wrap___waffle_rp_process_id(void) { return 42; }

int main(void) {
  sync();
  assert(sync_calls == 1);

  next_reboot_rc = 0;
  assert(reboot(RB_POWER_OFF) == 0);
  assert(reboot_calls == 1 && last_reboot_cmd == (int32_t)RB_POWER_OFF);
  assert(reboot(RB_AUTOBOOT) == 0);
  assert(reboot_calls == 2 && last_reboot_cmd == (int32_t)RB_AUTOBOOT);
  assert(reboot(RB_HALT_SYSTEM) == 0);
  assert(reboot_calls == 3 && last_reboot_cmd == (int32_t)RB_HALT_SYSTEM);

  next_reboot_rc = -EINVAL;
  errno = 0;
  assert(reboot(0) == -1 && errno == EINVAL);
  assert(reboot_calls == 4 && last_reboot_cmd == 0);

  next_reboot_rc = -EBUSY;
  errno = 0;
  assert(reboot(RB_POWER_OFF) == -1 && errno == EBUSY);
  assert(reboot_calls == 5);

  fake_fork_child = 1;
  errno = 0;
  assert(reboot(RB_POWER_OFF) == -1 && errno == EPERM);
  assert(reboot_calls == 5);
  fake_fork_child = 0;

  int bad_sigs[] = {-1, 32, 33, _NSIG, _NSIG + 10};
  for (unsigned i = 0; i < sizeof bad_sigs / sizeof bad_sigs[0]; i++) {
    errno = 0;
    assert(kill(-1, bad_sigs[i]) == -1 && errno == EINVAL);
    assert(kill_calls == 0 && probe_calls == 0);
  }

  next_kill_rc = 0;
  assert(kill(-1, 0) == 0);
  assert(kill_calls == 1 && probe_calls == 0 &&
         last_kill_pid == -1 && last_kill_sig == 0);

  assert(kill(-1, SIGTERM) == 0);
  assert(kill_calls == 2 && probe_calls == 0 &&
         last_kill_pid == -1 && last_kill_sig == SIGTERM);

  next_kill_rc = -ENOSYS;
  errno = 0;
  assert(kill(-1, SIGTERM) == -1 && errno == ENOSYS);
  assert(kill_calls == 3 && probe_calls == 0);

  next_kill_rc = -ESRCH;
  errno = 0;
  assert(kill(-1, 0) == -1 && errno == ESRCH);
  assert(kill_calls == 4 && probe_calls == 0);

  fake_fork_child = 1;
  errno = 0;
  assert(kill(-1, SIGTERM) == -1 && errno == EPERM);
  assert(kill_calls == 4);
  fake_fork_child = 0;

  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
  -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
  -Wl,--wrap=__waffle_runtime_fs_sync \
  -Wl,--wrap=__waffle_rp_reboot \
  -Wl,--wrap=__waffle_rp_kill \
  -Wl,--wrap=__waffle_rp_probe_process \
  -Wl,--wrap=__waffle_rp_process_id \
  "$work/pid1-syscalls-behavior.c" "$libdir/waffle-process.o" \
  -o "$work/pid1-syscalls-behavior.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  "$WASMTIME" run "${shell_wasmtime[@]}" -W unknown-imports-trap=y \
    "$work/pid1-syscalls-behavior.wasm"
fi

# 11. Linux event FDs (epoll, eventfd, timerfd, signalfd), POLLRDHUP, clocks, and sealed memfd.
cat > "$work/linux-events-behavior.c" <<'EOF'
#define _GNU_SOURCE
#define _WASI_EMULATED_MMAN
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <time.h>
#include <wasi/api.h>

_Static_assert(sizeof(struct epoll_event) == 16, "epoll_event size");
_Static_assert(offsetof(struct epoll_event, events) == 0, "epoll_event.events");
_Static_assert(offsetof(struct epoll_event, data) == 8, "epoll_event.data");
_Static_assert(sizeof(struct signalfd_siginfo) == 128, "signalfd_siginfo size");
_Static_assert(sizeof(struct itimerspec) == 32, "itimerspec size");
_Static_assert(POLLRDHUP == 0x0400, "POLLRDHUP");
_Static_assert(EPOLLRDHUP == 0x2000, "EPOLLRDHUP");
_Static_assert(F_SEAL_EXEC == 0x0020, "F_SEAL_EXEC");
_Static_assert(MFD_NOEXEC_SEAL == 0x0008U, "MFD_NOEXEC_SEAL");
_Static_assert(MFD_EXEC == 0x0010U, "MFD_EXEC");

struct test_raw_timespec {
  int64_t tv_sec;
  int32_t tv_nsec;
  int32_t pad;
};
struct test_raw_itimerspec {
  struct test_raw_timespec it_interval;
  struct test_raw_timespec it_value;
};

static uint32_t last_efd_init;
static int32_t last_efd_flags;
int32_t __wrap___waffle_rp_eventfd(uint32_t initval, int32_t flags) {
  last_efd_init = initval;
  last_efd_flags = flags;
  return 10;
}

static int32_t last_tfd_clock;
static int32_t last_tfd_flags;
int32_t __wrap___waffle_rp_timerfd_create(int32_t clockid, int32_t flags) {
  last_tfd_clock = clockid;
  last_tfd_flags = flags;
  return 11;
}

static int32_t last_tfd_set_flags;
static struct test_raw_itimerspec last_tfd_new;
int32_t __wrap___waffle_rp_timerfd_settime(
    int32_t fd, int32_t flags, const struct test_raw_itimerspec *new_val,
    struct test_raw_itimerspec *old_val) {
  assert(fd == 11);
  last_tfd_set_flags = flags;
  last_tfd_new = *new_val;
  if (old_val) {
    old_val->it_interval.tv_sec = 2;
    old_val->it_interval.tv_nsec = 300;
    old_val->it_value.tv_sec = 1;
    old_val->it_value.tv_nsec = 400;
  }
  return 0;
}

int32_t __wrap___waffle_rp_timerfd_gettime(
    int32_t fd, struct test_raw_itimerspec *curr) {
  assert(fd == 11);
  curr->it_interval.tv_sec = 5;
  curr->it_interval.tv_nsec = 600;
  curr->it_value.tv_sec = 7;
  curr->it_value.tv_nsec = 800;
  return 0;
}

static int32_t last_sfd_fd;
static uint64_t last_sfd_mask;
static int32_t last_sfd_flags;
int32_t __wrap___waffle_rp_signalfd(int32_t fd, const uint64_t *mask,
                                    int32_t flags) {
  last_sfd_fd = fd;
  last_sfd_mask = *mask;
  last_sfd_flags = flags;
  return 12;
}

static int32_t last_ep_create_flags;
int32_t __wrap___waffle_rp_epoll_create1(int32_t flags) {
  last_ep_create_flags = flags;
  return 13;
}

static int32_t last_ep_op;
static const struct epoll_event *last_ep_ev;
int32_t __wrap___waffle_rp_epoll_ctl(int32_t epfd, int32_t op, int32_t fd,
                                     const struct epoll_event *ev) {
  assert(epfd == 13 && fd == 10);
  last_ep_op = op;
  last_ep_ev = ev;
  return 0;
}

static int64_t last_ep_timeout_ns;
static int last_ep_has_mask;
static uint64_t last_ep_mask;
int32_t __wrap___waffle_rp_epoll_pwait(int32_t epfd, struct epoll_event *events,
                                       int32_t maxevents, int64_t timeout_ns,
                                       const uint64_t *sigmask,
                                       int32_t *out_count) {
  assert(epfd == 13 && events != NULL && maxevents == 4);
  last_ep_timeout_ns = timeout_ns;
  last_ep_has_mask = sigmask != NULL;
  last_ep_mask = sigmask ? *sigmask : 0;
  events[0].events = EPOLLIN | EPOLLRDHUP;
  events[0].data.u64 = 0x123456789abcdef0ULL;
  *out_count = 1;
  return 0;
}

static uint32_t last_memfd_flags;
__wasi_errno_t __waffle_memfd_create_hook(const char *name, uint32_t len,
                                          uint32_t flags, uint32_t *fd) {
  assert(len == 3 && memcmp(name, "xkb", 3) == 0);
  last_memfd_flags = flags;
  *fd = 14;
  return 0;
}

__wasi_eventtype_t __waffle_poll_fd_state_hook(void) { return 3; }

static size_t last_poll_nsubs;
static __wasi_eventtype_t last_poll_tags[4];
__wasi_errno_t __wrap___imported_wasi_snapshot_preview1_poll_oneoff(
    const __wasi_subscription_t *in, __wasi_event_t *out, size_t nsubs, size_t *nevents) {
  last_poll_nsubs = nsubs;
  for (size_t i = 0; i < nsubs && i < 4; i++) last_poll_tags[i] = in[i].u.tag;
  out[0].userdata = in[0].userdata;
  out[0].error = 0;
  out[0].type = in[0].u.tag;
  out[0].fd_readwrite.nbytes = 0;
  out[0].fd_readwrite.flags = (__wasi_eventrwflags_t)(0x8000 | 0x4000 | 0x0100);
  *nevents = 1;
  return 0;
}

int main(void) {
  assert(eventfd(5, EFD_CLOEXEC | EFD_NONBLOCK | EFD_SEMAPHORE) == 10);
  assert(last_efd_init == 5 && last_efd_flags == (1 | 2 | 4));
  errno = 0;
  assert(eventfd(0, 0x800) == -1 && errno == EINVAL);
  errno = 0;
  assert(eventfd_read(10, NULL) == -1 && errno == EFAULT);

  assert(timerfd_create(CLOCK_REALTIME, 0) == 11 && last_tfd_clock == 0);
  assert(timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC) == 11 &&
         last_tfd_clock == 1 && last_tfd_flags == 1);
  assert(timerfd_create(CLOCK_BOOTTIME, TFD_NONBLOCK) == 11 &&
         last_tfd_clock == 7 && last_tfd_flags == 2);
  assert(timerfd_create(CLOCK_REALTIME_ALARM, 0) == 11 && last_tfd_clock == 8);
  assert(timerfd_create(CLOCK_BOOTTIME_ALARM, 0) == 11 && last_tfd_clock == 9);
  errno = 0;
  assert(timerfd_create(NULL, 0) == -1 && errno == EINVAL);

  struct itimerspec spec = {{3, 100}, {4, 200}};
  struct itimerspec old = {0};
  assert(timerfd_settime(11, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &spec,
                         &old) == 0);
  assert(last_tfd_set_flags == (1 | 2));
  assert(last_tfd_new.it_interval.tv_sec == 3 &&
         last_tfd_new.it_value.tv_nsec == 200);
  assert(old.it_interval.tv_sec == 2 && old.it_value.tv_nsec == 400);
  struct itimerspec cur = {0};
  assert(timerfd_gettime(11, &cur) == 0);
  assert(cur.it_interval.tv_sec == 5 && cur.it_value.tv_nsec == 800);

  sigset_t mask;
  sigemptyset(&mask);
  sigaddset(&mask, SIGUSR1);
  assert(signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK) == 12);
  assert(last_sfd_fd == -1 && last_sfd_flags == (1 | 2));
  assert(last_sfd_mask == (1ULL << (SIGUSR1 - 1)));
  errno = 0;
  assert(signalfd(-1, NULL, 0) == -1 && errno == EFAULT);

  errno = 0;
  assert(epoll_create(0) == -1 && errno == EINVAL);
  assert(epoll_create(1) == 13 && last_ep_create_flags == 0);
  assert(epoll_create1(EPOLL_CLOEXEC) == 13 && last_ep_create_flags == 1);
  struct epoll_event ev = {.events = EPOLLIN | EPOLLET, .data = {.u64 = 77}};
  assert(epoll_ctl(13, EPOLL_CTL_ADD, 10, &ev) == 0 &&
         last_ep_op == EPOLL_CTL_ADD && last_ep_ev == &ev);
  assert(epoll_ctl(13, EPOLL_CTL_DEL, 10, NULL) == 0 &&
         last_ep_op == EPOLL_CTL_DEL && last_ep_ev == NULL);
  errno = 0;
  assert(epoll_ctl(13, EPOLL_CTL_ADD, 10, NULL) == -1 && errno == EFAULT);

  struct epoll_event out[4];
  assert(epoll_wait(13, out, 4, -1) == 1 && last_ep_timeout_ns == -1 &&
         !last_ep_has_mask && out[0].events == (EPOLLIN | EPOLLRDHUP) &&
         out[0].data.u64 == 0x123456789abcdef0ULL);
  assert(epoll_pwait(13, out, 4, 25, &mask) == 1 &&
         last_ep_timeout_ns == 25000000LL && last_ep_has_mask &&
         last_ep_mask == (1ULL << (SIGUSR1 - 1)));
  struct timespec ts = {1, 500};
  assert(epoll_pwait2(13, out, 4, &ts, NULL) == 1 &&
         last_ep_timeout_ns == 1000000500LL && !last_ep_has_mask);
  struct timespec huge = {INT64_MAX / 1000, 0};
  assert(epoll_pwait2(13, out, 4, &huge, NULL) == 1 &&
         last_ep_timeout_ns == INT64_MAX);
  struct timespec bad_ts = {0, 1000000000L};
  errno = 0;
  assert(epoll_pwait2(13, out, 4, &bad_ts, NULL) == -1 && errno == EINVAL);

  assert(memfd_create("xkb", MFD_CLOEXEC | MFD_ALLOW_SEALING | MFD_NOEXEC_SEAL) == 14);
  assert(last_memfd_flags == (MFD_CLOEXEC | MFD_ALLOW_SEALING | MFD_NOEXEC_SEAL));
  assert(memfd_create("xkb", MFD_HUGETLB | MFD_EXEC) == 14);
  errno = 0;
  assert(memfd_create("xkb", 0x20U) == -1 && errno == EINVAL);

  struct pollfd pfd = {.fd = 10, .events = POLLIN | POLLOUT | POLLRDHUP};
  assert(poll(&pfd, 1, -1) == 1);
  assert(last_poll_nsubs == 2 && last_poll_tags[0] == __WASI_EVENTTYPE_FD_READ &&
         last_poll_tags[1] == __WASI_EVENTTYPE_FD_WRITE);
  assert(pfd.revents == (POLLIN | POLLRDHUP));

  pfd.events = POLLRDHUP;
  pfd.revents = 0;
  assert(poll(&pfd, 1, -1) == 1);
  assert(last_poll_nsubs == 1 && last_poll_tags[0] == 4);
  assert(pfd.revents == POLLRDHUP);

  struct timespec res = {0};
  assert(clock_getres(CLOCK_BOOTTIME, &res) == 0);
  assert(clock_getres(CLOCK_BOOTTIME, NULL) == 0);
  struct timespec now = {0};
  assert(clock_gettime(CLOCK_BOOTTIME, &now) == 0);

  struct timespec zero = {0, 0};
  last_poll_nsubs = 0;
  assert(clock_nanosleep(CLOCK_BOOTTIME, 0, &zero, NULL) == 0);
  assert(last_poll_nsubs == 1 && last_poll_tags[0] == __WASI_EVENTTYPE_CLOCK);
  assert(clock_nanosleep(CLOCK_BOOTTIME, TIMER_ABSTIME, &zero, NULL) == 0);
  last_poll_nsubs = 0;
  assert(clock_nanosleep(CLOCK_REALTIME_ALARM, 0, &zero, NULL) == ENOTSUP);
  assert(clock_nanosleep(CLOCK_BOOTTIME_ALARM, 0, &zero, NULL) == ENOTSUP);
  assert(last_poll_nsubs == 0);

  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
  -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
  -Wl,--wrap=__waffle_rp_eventfd \
  -Wl,--wrap=__waffle_rp_timerfd_create \
  -Wl,--wrap=__waffle_rp_timerfd_settime \
  -Wl,--wrap=__waffle_rp_timerfd_gettime \
  -Wl,--wrap=__waffle_rp_signalfd \
  -Wl,--wrap=__waffle_rp_epoll_create1 \
  -Wl,--wrap=__waffle_rp_epoll_ctl \
  -Wl,--wrap=__waffle_rp_epoll_pwait \
  -Wl,--wrap=__imported_wasi_snapshot_preview1_poll_oneoff \
  "$work/linux-events-behavior.c" \
  -o "$work/linux-events-behavior.wasm"
if [[ -n "${WASMTIME:-}" ]]; then
  "$WASMTIME" run "${shell_wasmtime[@]}" -W unknown-imports-trap=y \
    "$work/linux-events-behavior.wasm"
fi

# Verify unwrapped clock_getres(CLOCK_BOOTTIME, NULL) leaves address 0 intact and
# clock_nanosleep(CLOCK_BOOTTIME, ...) succeeds directly under real WASI (no wraps).
cat > "$work/boottime-clock-direct.c" <<'EOF'
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>

int main(void) {
  volatile uint8_t *zero_page = (volatile uint8_t *)(uintptr_t)0;
  uint8_t saved[16];
  for (int i = 0; i < 16; i++) {
    saved[i] = zero_page[i];
    zero_page[i] = 0x5a;
  }
  assert(clock_getres(CLOCK_BOOTTIME, NULL) == 0);
  int untouched = 1;
  for (int i = 0; i < 16; i++) {
    if (zero_page[i] != 0x5a) untouched = 0;
    zero_page[i] = saved[i];
  }
  assert(untouched);
  struct timespec zero = {0, 0};
  assert(clock_nanosleep(CLOCK_BOOTTIME, 0, &zero, NULL) == 0);
  assert(clock_nanosleep(CLOCK_BOOTTIME, TIMER_ABSTIME, &zero, NULL) == 0);
  assert(clock_nanosleep(CLOCK_REALTIME_ALARM, 0, &zero, NULL) == ENOTSUP);
  assert(clock_nanosleep(CLOCK_BOOTTIME_ALARM, 0, &zero, NULL) == ENOTSUP);
  return 0;
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
  -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
  "$work/boottime-clock-direct.c" -o "$work/boottime-clock-direct.wasm"
if LC_ALL=C grep -aFq runtime_proc "$work/boottime-clock-direct.wasm"; then
  echo "FAIL: boottime-clock-direct imported runtime_proc" >&2
  exit 1
fi
if [[ -n "${WASMTIME:-}" ]]; then
  "$WASMTIME" run "${shell_wasmtime[@]}" "$work/boottime-clock-direct.wasm"
fi

# Verify isolated --gc-sections import hygiene for signalfd (must not pull sigtimedwait).
cat > "$work/signalfd-only-imports.c" <<'EOF'
#define _GNU_SOURCE
#include <signal.h>
#include <sys/signalfd.h>
int main(void) {
  sigset_t set;
  sigemptyset(&set);
  return signalfd(-1, &set, 0);
}
EOF
"$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
  -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
  "$work/signalfd-only-imports.c" -o "$work/signalfd-only-imports.wasm"
if LC_ALL=C grep -aFq sigtimedwait "$work/signalfd-only-imports.wasm"; then
  echo "FAIL: signalfd-only binary pulled runtime_proc.sigtimedwait" >&2
  exit 1
fi

# What the inotify calls hand to the kernel, when libc keeps the working directory and when the
# kernel does.
inotify_test() {
  "$clang" --target="$target" --sysroot="$sysroot" -O2 -Wall -Werror "${shell_flags[@]}" \
    -Wl,--gc-sections -Wl,--fatal-warnings -Wl,--max-memory=268435456 \
    -Wl,--wrap=__waffle_rf_inotify_init1,--wrap=__waffle_rf_inotify_add_watch \
    -Wl,--wrap=__waffle_rf_inotify_rm_watch \
    "$repo_root/scripts/inotify.c" "$@" -o "$work/inotify.wasm"
  if [[ -z "${WASMTIME:-}" ]]; then return; fi
  rm -rf "$work/inotify-root"
  mkdir "$work/inotify-root"
  diff -u <(echo 'inotify ok') \
    <("$WASMTIME" run "${shell_wasmtime[@]}" -W unknown-imports-trap=y \
        --dir "$work/inotify-root::/" "$work/inotify.wasm")
}
inotify_test
inotify_test -DKERNEL_CWD "$libdir/waffle-process.o"

# 12. Link closure: archives and opt-in objects resolve on their own, and headers declare only
#     functions the sysroot defines.
bash "$(dirname "${BASH_SOURCE[0]}")/check-sysroot-closure.sh" "$sysroot" "$target"

echo "All Waffle sysroot smoke proofs passed for $target."
