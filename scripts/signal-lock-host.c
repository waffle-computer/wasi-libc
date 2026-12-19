// Run signal-locks.c on a threads engine without runtime_proc. Script only
// the imports. Real pthreads, locks, handlers, cancellation and SjLj run in
// the guest. Like Waffle, try delivery at each descriptor return and again
// on leaving the outermost critical section.
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <wasi/api.h>
#include <wasi/waffle_signal_modes.h>

enum { FIRST_FD = 4, INVALID = 999, WORKER = 2 };
static _Thread_local int depth, pending;
static int next_fd = FIRST_FD;
extern int32_t __waffle_signal_dispatch(void);

static void deliver(void) {
  if (depth || !pending) return;
  depth++;
  __waffle_signal_dispatch();
  depth = 0;
}

int thread_kill(int local, int sig) {
  assert(!pending);
  pending = sig;
  return 0;
}

int __waffle_rp_thread_kill(int local, int sig) { return thread_kill(local, sig); }
int thread_id_of(int local) { return local; }
int __waffle_rp_thread_id(void) { return WORKER; }
int __waffle_rp_thread_exit(void) { return 0; }

int __waffle_runtime_signal(int sig, int mode) {
  if (mode == RP_SIGNAL_RAISE) {
    pending = sig;
    deliver();
    return 0;
  }
  if (sig) return 0;
  if (mode == RP_SIGNAL_CRITICAL_ENTER) {
    depth++;
    return 0;
  }
  assert(depth > 0);
  depth--;
  if (mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH) deliver();
  return 0;
}

int __waffle_runtime_claim_signal(void *info) {
  int sig = pending;
  pending = 0;
  return sig;
}

int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  if (old) *old = 0;
  return 0;
}

int __waffle_runtime_fs_cwd_route(void) { return 1; }
uint32_t __waffle_runtime_fs_getcwd(char *buf, uint32_t cap, uint32_t *used) {
  __builtin_trap();
}

uint32_t __waffle_runtime_fs_path_open_mode(uint32_t dir, uint32_t lookup,
    const char *path, uint32_t len, uint32_t flags, uint64_t base, uint64_t inheriting,
    uint32_t fdflags, uint32_t mode, __wasi_fd_t *out) {
  __builtin_trap();
}

__wasi_errno_t __real___wasi_fd_fdstat_get(__wasi_fd_t, __wasi_fdstat_t *);
__wasi_errno_t __wrap___wasi_fd_fdstat_get(__wasi_fd_t fd, __wasi_fdstat_t *out) {
  if (fd != AT_FDCWD) return __real___wasi_fd_fdstat_get(fd, out);
  assert(!depth);
  *out = (__wasi_fdstat_t){.fs_rights_inheriting = UINT64_MAX};
  return 0;
}

__wasi_errno_t __wrap___imported_wasi_snapshot_preview1_path_open(
    __wasi_fd_t fd, __wasi_lookupflags_t flags, const char *path, size_t len,
    __wasi_oflags_t oflags, __wasi_rights_t base, __wasi_rights_t inheriting,
    __wasi_fdflags_t fdflags, __wasi_fd_t *out) {
  assert(!depth && len == 1 && *path == '/');
  *out = next_fd++;
  deliver();
  return 0;
}

int __waffle_rp_fd_dup(uint32_t fd, uint32_t target, uint32_t flags) {
  deliver();
  return target;
}

int __waffle_rp_fd_cloexec(uint32_t fd, int mode) { __builtin_trap(); }

int __wrap___imported_wasi_snapshot_preview1_fd_close(int fd) {
  deliver();
  return fd == INVALID ? EBADF : 0;
}
