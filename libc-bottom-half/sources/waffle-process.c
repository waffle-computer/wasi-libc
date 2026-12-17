// Waffle's POSIX process surface over the runtime_proc kernel imports.
// Linking waffle-process.o replaces libc.a's stock WASI pipe, dup and
// close-on-exec behaviour and adds getpid, getppid, gettid, kill, reboot,
// wait, waitpid, waitid, wait3, wait4, posix_spawn, the exec family and the
// resource limits behind libc.a's getrlimit and setrlimit.
#define _GNU_SOURCE
#include <wasi/api.h>
#if !defined(__wasip1__)
#error "waffle-process.c is only built for WASI preview 1"
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wasi/preopen_path.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_fork.h>
#include <wasi/waffle_process.h>
#include <wasi/waffle_reserved_signals.h>
#include "../../libc-top-half/musl/src/process/fdop.h"

#define RUNTIME_PROC(name)                                                     \
  __attribute__((import_module("runtime_proc"), import_name(name)))

RUNTIME_PROC("pipe2") extern int32_t __waffle_rp_pipe2(int32_t *fds,
                                                       uint32_t flags);
RUNTIME_PROC("dup") extern int32_t __waffle_rp_dup(uint32_t fd);
RUNTIME_PROC("fd_dup") extern int32_t
    __waffle_rp_fd_dup(uint32_t fd, uint32_t target, uint32_t flags);
RUNTIME_PROC("fill_stdio") extern int32_t __waffle_rp_fill_stdio(int32_t fd);
RUNTIME_PROC("fd_cloexec") extern int32_t __waffle_rp_fd_cloexec(uint32_t fd,
                                                                 int32_t mode);
RUNTIME_PROC("process_id") extern int32_t __waffle_rp_process_id(void);
RUNTIME_PROC("thread_id") extern int32_t __waffle_rp_thread_id(void);
#ifdef _REENTRANT
RUNTIME_PROC("thread_id_of") extern int32_t
    __waffle_rp_thread_id_of(int32_t local);
RUNTIME_PROC("thread_kill") extern int32_t
    __waffle_rp_thread_kill(int32_t local, int32_t signal);
RUNTIME_PROC("thread_exit") extern int32_t __waffle_rp_thread_exit(void);
#endif
RUNTIME_PROC("parent_process_id") extern int32_t
    __waffle_rp_parent_process_id(void);
RUNTIME_PROC("prlimit") extern int32_t
    __waffle_rp_prlimit(int32_t pid, int32_t resource,
                        const struct rlimit *next, struct rlimit *old);
RUNTIME_PROC("kill") extern int32_t __waffle_rp_kill(int32_t pid,
                                                     int32_t signal);
RUNTIME_PROC("kill_group") extern int32_t __waffle_rp_kill_group(int32_t pgid,
                                                                 int32_t signal);
RUNTIME_PROC("setsid") extern int32_t __waffle_rp_setsid(void);
RUNTIME_PROC("setpgid") extern int32_t __waffle_rp_setpgid(int32_t pid,
                                                           int32_t pgid);
RUNTIME_PROC("getpgid") extern int32_t __waffle_rp_getpgid(int32_t pid);
RUNTIME_PROC("getsid") extern int32_t __waffle_rp_getsid(int32_t pid);
RUNTIME_PROC("probe_process") extern int32_t
    __waffle_rp_probe_process(int32_t pid);
RUNTIME_PROC("waitid") extern int32_t
    __waffle_rp_waitid(int32_t idtype, int32_t id, int32_t options, void *out);
RUNTIME_PROC("poll") extern int32_t __waffle_rp_poll(const void *subscriptions,
                                                     uint32_t count,
                                                     int32_t timeout,
                                                     void *events);
RUNTIME_PROC("job_of") extern int32_t __waffle_rp_job_of(int32_t pid);
RUNTIME_PROC("spawn") extern int32_t __waffle_rp_spawn(const char *json,
                                                       uint32_t len);
RUNTIME_PROC("exec") extern int32_t __waffle_rp_exec(const char *json,
                                                     uint32_t len);
RUNTIME_PROC("start_status") extern int32_t
    __waffle_rp_start_status(int32_t pid);
RUNTIME_PROC("release_start_status") extern int32_t
    __waffle_rp_release_start_status(int32_t pid);
RUNTIME_PROC("clock_nanosleep") extern int32_t
    __waffle_rp_clock_nanosleep(int32_t clock_id, int32_t flags,
                                const void *req, void *rem);
RUNTIME_PROC("reboot") extern int32_t __waffle_rp_reboot(int32_t cmd);

// Resolve libc's weak filesystem, abort and TTY hooks for Waffle programs.
// These references select the archive members. Section collection drops
// the pointers and any hooks the program never calls.
extern __wasi_errno_t __waffle_getcwd_hook(char *, uint32_t, uint32_t *);
__attribute__((__visibility__("hidden"))) __wasi_errno_t (
    *const __waffle_fs_hooks_link)(char *, uint32_t, uint32_t *) =
    __waffle_getcwd_hook;
extern void __waffle_abort(void);
__attribute__((__visibility__("hidden"))) void (*const __waffle_abort_link)(void) =
    __waffle_abort;
extern int32_t __waffle_tty_ioctl_hook(int32_t fd, uint32_t request,
                                       uint32_t arg);
__attribute__((__visibility__("hidden"))) int32_t (
    *const __waffle_proc_tty_hooks_link)(int32_t, uint32_t, uint32_t) =
    __waffle_tty_ioctl_hook;

// runtime_proc flag bits (docs/host-abi.md, "Descriptor flags").
#define RP_CLOEXEC 1u
#define RP_DUP_EXACT 2u
// runtime_proc.poll subscription kinds.
#define RP_POLL_CHILD_START 6u

static int fail(int32_t result) {
  errno = -result;
  return -1;
}

static int descriptor_result(int32_t result) {
  return result < 0 ? fail(result) : result;
}

// Makes both ends of a new pipe nonblocking. No other code has the descriptors
// yet, so nobody sees a pipe that still blocks.
static int set_nonblocking(const int32_t pair[2]) {
  __wasi_errno_t error =
      __wasi_fd_fdstat_set_flags(pair[0], __WASI_FDFLAGS_NONBLOCK);
  if (error == 0)
    error = __wasi_fd_fdstat_set_flags(pair[1], __WASI_FDFLAGS_NONBLOCK);
  return error;
}

// Any flag but O_CLOEXEC and O_NONBLOCK fails before a pipe is created, also
// O_EXCL, which asks Linux for a notification pipe. <fcntl.h> has no O_DIRECT.
int pipe2(int fd[2], int flags) {
  if ((flags & ~(O_CLOEXEC | O_NONBLOCK)) != 0) {
    errno = EINVAL;
    return -1;
  }
  int32_t pair[2];
  int32_t result =
      __waffle_rp_pipe2(pair, (flags & O_CLOEXEC) != 0 ? RP_CLOEXEC : 0);
  if (result < 0)
    return fail(result);
  int error = (flags & O_NONBLOCK) != 0 ? set_nonblocking(pair) : 0;
  if (error != 0) {
    __close_nocancel(pair[0]);
    __close_nocancel(pair[1]);
    errno = error;
    return -1;
  }
  fd[0] = pair[0];
  fd[1] = pair[1];
  return 0;
}

int pipe(int fd[2]) { return pipe2(fd, 0); }

int dup(int fd) {
  if (fd < 0) {
    errno = EBADF;
    return -1;
  }
  // Not fd_dup from 0, which is F_DUPFD: with RLIMIT_NOFILE at 0 that is EINVAL
  // and dup is EMFILE.
  return descriptor_result(__waffle_rp_dup(fd));
}

__attribute__((__weak__)) int32_t
__wasilibc_dup_exact_preopen_fd(int fd, int newfd, uint32_t mode,
                                 __wasilibc_dup_fn dup_fn) {
  return dup_fn(fd, newfd, mode);
}

int __dup3(int fd, int newfd, int flags) {
  if ((flags & ~O_CLOEXEC) != 0 || fd == newfd) {
    errno = EINVAL;
    return -1;
  }
  if (fd < 0 || newfd < 0) {
    errno = EBADF;
    return -1;
  }
  uint32_t mode = RP_DUP_EXACT | ((flags & O_CLOEXEC) != 0 ? RP_CLOEXEC : 0);
  return descriptor_result(
      __wasilibc_dup_exact_preopen_fd(fd, newfd, mode, __waffle_rp_fd_dup));
}

int dup3(int fd, int newfd, int flags) { return __dup3(fd, newfd, flags); }

int dup2(int fd, int newfd) {
  if (fd < 0 || newfd < 0) {
    errno = EBADF;
    return -1;
  }
  // dup2(fd, fd) checks fd and changes nothing, close-on-exec included.
  if (fd == newfd) {
    int32_t result = __waffle_rp_fd_cloexec(fd, WAFFLE_CLOEXEC_QUERY);
    return result < 0 ? fail(result) : newfd;
  }
  return descriptor_result(
      __wasilibc_dup_exact_preopen_fd(fd, newfd, RP_DUP_EXACT, __waffle_rp_fd_dup));
}

int __waffle_fill_stdio(int fd) {
  if (fd < STDIN_FILENO || fd > STDERR_FILENO) {
    errno = EINVAL;
    return -1;
  }
  return descriptor_result(__waffle_rp_fill_stdio(fd));
}

int __waffle_fd_cloexec(int fd, int mode) {
  if (fd < 0) {
    errno = EBADF;
    return -1;
  }
  return descriptor_result(__waffle_rp_fd_cloexec(fd, mode));
}

int __waffle_fd_dupfd(int fd, int minfd, int cloexec) {
  if (fd < 0) {
    errno = EBADF;
    return -1;
  }
  int32_t result = __waffle_rp_fd_dup(fd, minfd, cloexec ? RP_CLOEXEC : 0);
  // fcntl reports an unsupported command as EINVAL. dup keeps the host's
  // ENOTSUP.
  return descriptor_result(result == -ENOTSUP ? -EINVAL : result);
}

pid_t getpid(void) { return __waffle_rp_process_id(); }

pid_t getppid(void) { return __waffle_rp_parent_process_id(); }

// The pthread startup ID is local to the image. Procfs uses the public task ID.
pid_t gettid(void) { return __waffle_rp_thread_id(); }

// Reads and changes the calling process's resource limits as Linux's prlimit64
// does, with struct rlimit's layout. Returns 0 or a negative errno. libc.a's
// getrlimit, setrlimit, prlimit and sysconf reach it weakly.
int __waffle_prlimit_hook(pid_t pid, int resource, const struct rlimit *next,
                          struct rlimit *old) {
  return __waffle_rp_prlimit(pid, resource, next, old);
}

#ifdef _REENTRANT
// Another thread's task ID from its local thread number, or a negative errno.
// libc.a's pthread_getname_np and pthread_setname_np reach it weakly.
int __waffle_thread_id_of_hook(int local) {
  return __waffle_rp_thread_id_of(local);
}

// Sends a signal to one thread of this process by its local thread number,
// or checks it exists for signal 0. Returns 0 or a negative errno. libc.a's
// pthread_kill and a secondary thread's raise reach it weakly.
int __waffle_thread_kill_hook(int local, int sig) {
  return __waffle_rp_thread_kill(local, sig);
}

// Announces that the calling secondary thread is finishing, so the kernel
// frees its place in the thread limits before libc wakes a joiner. Returns 0
// or a negative errno. libc.a's thread exit reaches it weakly and ignores it.
int __waffle_thread_exit_hook(void) { return __waffle_rp_thread_exit(); }
#endif

static int kill_group_dispatch(int32_t pgid, int sig) {
  int32_t result = __waffle_rp_kill_group(pgid, sig);
  if (result < 0)
    return fail(result);
  // The host checks fatal outcomes and dispatches handled signals targeting the
  // caller inside runtime_proc.kill_group before returning.
  return 0;
}

// Defined in waffle-signal-ops.c: raise() without thread routing.
__attribute__((__visibility__("hidden"))) int __waffle_raise_main(int sig);

static int valid_kill_signal(int sig) {
  return sig == 0 || (sig >= 1 && sig < _NSIG && (sig < 32 || sig > 33));
}

int kill(pid_t pid, int sig) {
  if (__waffle_fork_is_child && __waffle_fork_is_child()) {
    if (pid != 0 && pid != __waffle_rp_process_id()) {
      errno = EPERM;
      return -1;
    }
    if (!valid_kill_signal(sig)) {
      errno = EINVAL;
      return -1;
    }
    if (sig == 0)
      return 0;
    // The child's only thread runs as its main image.
    return __waffle_raise_main(sig);
  }
  if (pid == 0)
    return kill_group_dispatch(0, sig);
  if (pid == -1) {
    if (!valid_kill_signal(sig)) {
      errno = EINVAL;
      return -1;
    }
    int32_t result = __waffle_rp_kill(-1, sig);
    if (result < 0)
      return fail(result);
    return 0;
  }
  if (pid == INT_MIN) {
    errno = ESRCH;
    return -1;
  }
  if (pid < -1)
    return kill_group_dispatch(-pid, sig);
  int32_t result =
      sig == 0 ? __waffle_rp_probe_process(pid) : __waffle_rp_kill(pid, sig);
  if (result < 0)
    return fail(result);
  // The host checks fatal outcomes and dispatches handled signals targeting the
  // caller inside runtime_proc.kill before returning.
  return 0;
}

int killpg(pid_t pgrp, int sig) {
  if (pgrp < 0) {
    errno = EINVAL;
    return -1;
  }
  return kill_group_dispatch(pgrp, sig);
}

int reboot(int cmd) {
  if (__waffle_fork_is_child && __waffle_fork_is_child()) {
    errno = EPERM;
    return -1;
  }
  int32_t result = __waffle_rp_reboot((int32_t)cmd);
  if (result < 0)
    return fail(result);
  return 0;
}

pid_t setsid(void) { return descriptor_result(__waffle_rp_setsid()); }

int setpgid(pid_t pid, pid_t pgid) {
  return descriptor_result(__waffle_rp_setpgid(pid, pgid));
}

pid_t getpgid(pid_t pid) { return descriptor_result(__waffle_rp_getpgid(pid)); }

pid_t getsid(pid_t pid) { return descriptor_result(__waffle_rp_getsid(pid)); }

pid_t getpgrp(void) { return descriptor_result(__waffle_rp_getpgid(0)); }

struct waffle_waitid_result {
  int32_t pid;
  int32_t code;
  int32_t status;
  int32_t uid;
  int32_t signo;
};

_Static_assert(sizeof(struct waffle_waitid_result) == 20,
               "waffle_waitid_result must be 20 bytes");

struct poll_subscription {
  uint32_t kind;
  uint32_t id;
  uint64_t userdata;
};

struct poll_event {
  uint64_t userdata;
  uint32_t kind;
  uint32_t flags;
};

static int decode_waitid_target(idtype_t idtype, id_t id, int32_t *raw_id) {
  switch (idtype) {
  case P_ALL:
    *raw_id = 0;
    return 0;
  case P_PID:
    if (id == 0 || id > (id_t)INT32_MAX)
      return -EINVAL;
    *raw_id = (int32_t)id;
    return 0;
  case P_PGID:
    if (id > (id_t)INT32_MAX)
      return -EINVAL;
    *raw_id = (int32_t)id;
    return 0;
  default:
    return -EINVAL;
  }
}

static int waitid_point(idtype_t idtype, id_t id, siginfo_t *infop,
                        int options) {
  int32_t raw_id = 0;
  int target_err = decode_waitid_target(idtype, id, &raw_id);
  if (target_err < 0)
    return fail(target_err);
  struct waffle_waitid_result raw;
  int32_t rc = WAFFLE_CANCEL_WINDOW(
      -EINTR, __waffle_rp_waitid((int32_t)idtype, raw_id, options, &raw));
  if (rc < 0)
    return fail(rc);
  if (infop == NULL)
    return 0;
  memset(infop, 0, sizeof *infop);
  if (raw.pid == 0)
    return 0;
  infop->si_signo = raw.signo;
  infop->si_code = raw.code;
  infop->si_pid = raw.pid;
  infop->si_uid = (uid_t)raw.uid;
  infop->si_status = raw.status;
  return 0;
}

// A reaped child is a committed result: the cancel acts at the next point.
int waitid(idtype_t idtype, id_t id, siginfo_t *infop, int options) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      waitid_point(idtype, id, infop, options));
}

static int waitid_status(const struct waffle_waitid_result *raw, int *status) {
  switch (raw->code) {
  case CLD_EXITED:
    *status = (raw->status & 0xff) << 8;
    return 0;
  case CLD_KILLED:
    *status = raw->status & 0x7f;
    return 0;
  case CLD_DUMPED:
    *status = (raw->status & 0x7f) | 0x80;
    return 0;
  case CLD_STOPPED:
    *status = ((raw->status & 0xff) << 8) | 0x7f;
    return 0;
  case CLD_CONTINUED:
    *status = 0xffff;
    return 0;
  default:
    errno = EIO;
    return -1;
  }
}

static pid_t waitpid_point(pid_t pid, int *status, int options) {
  if ((options & ~(WNOHANG | WUNTRACED | WCONTINUED)) != 0) {
    errno = EINVAL;
    return -1;
  }
  if (pid == INT_MIN) {
    errno = ECHILD;
    return -1;
  }
  int32_t idtype = P_PGID;
  int32_t id = 0;
  if (pid > 0) {
    idtype = P_PID;
    id = (int32_t)pid;
  } else if (pid == -1) {
    idtype = P_ALL;
  } else if (pid < -1) {
    id = (int32_t)(-pid);
  }
  int32_t wait_options =
      WEXITED | (options & (WNOHANG | WUNTRACED | WCONTINUED));
  struct waffle_waitid_result raw;
  int32_t rc = WAFFLE_CANCEL_WINDOW(
      -EINTR, __waffle_rp_waitid(idtype, id, wait_options, &raw));
  if (rc < 0)
    return fail(rc);
  if (raw.pid == 0)
    return 0;
  int decoded;
  if (waitid_status(&raw, &decoded) < 0)
    return -1;
  if (status)
    *status = decoded;
  return (pid_t)raw.pid;
}

pid_t waitpid(pid_t pid, int *status, int options) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      waitpid_point(pid, status, options));
}

pid_t __waitpid_nocancel(pid_t pid, int *status, int options) {
  return waitpid_point(pid, status, options);
}

pid_t wait(int *status) { return waitpid(-1, status, 0); }

struct waffle_raw_timespec {
  int64_t tv_sec;
  int32_t tv_nsec;
  int32_t _pad;
};
_Static_assert(sizeof(struct waffle_raw_timespec) == 16,
               "waffle_raw_timespec must be 16 bytes");

int __waffle_clock_nanosleep_hook(int32_t clock_id, int flags,
                                  const struct timespec *rqtp,
                                  struct timespec *rmtp) {
  if (rqtp == NULL)
    return EFAULT;
  if (rqtp->tv_sec < 0 || rqtp->tv_nsec < 0 || rqtp->tv_nsec >= 1000000000L)
    return EINVAL;
  struct waffle_raw_timespec raw_req = {
      .tv_sec = (int64_t)rqtp->tv_sec,
      .tv_nsec = (int32_t)rqtp->tv_nsec,
      ._pad = 0,
  };
  struct waffle_raw_timespec raw_rem = {0, 0, 0};
  int write_rem = (flags & TIMER_ABSTIME) == 0 && rmtp != NULL;
  // The block of the clock_nanosleep cancellation point.
  struct waffle_raw_timespec *rem = write_rem ? &raw_rem : NULL;
  int32_t rc = WAFFLE_CANCEL_WINDOW(
      -EINTR, __waffle_rp_clock_nanosleep(clock_id, flags, &raw_req, rem));
  if (rc == -EINTR && write_rem) {
    rmtp->tv_sec = (time_t)raw_rem.tv_sec;
    rmtp->tv_nsec = (long)raw_rem.tv_nsec;
  }
  return rc < 0 ? -rc : 0;
}

struct json_buf {
  char *data;
  size_t len;
  size_t cap;
  int oom;
};

static int json_reserve(struct json_buf *buf, size_t extra) {
  if (buf->oom)
    return 0;
  if (extra > SIZE_MAX - buf->len) {
    buf->oom = 1;
    return 0;
  }
  size_t needed = buf->len + extra;
  if (needed <= buf->cap)
    return 1;
  size_t next = buf->cap ? buf->cap : 256u;
  while (next < needed) {
    if (next > SIZE_MAX / 2u) {
      next = needed;
      break;
    }
    next *= 2u;
  }
  char *grown = realloc(buf->data, next);
  if (!grown) {
    buf->oom = 1;
    return 0;
  }
  buf->data = grown;
  buf->cap = next;
  return 1;
}

static void json_append_bytes(struct json_buf *buf, const char *s, size_t n) {
  if (!json_reserve(buf, n))
    return;
  memcpy(buf->data + buf->len, s, n);
  buf->len += n;
}

static void json_append_lit(struct json_buf *buf, const char *s) {
  json_append_bytes(buf, s, strlen(s));
}

static void json_append_char(struct json_buf *buf, char c) {
  if (!json_reserve(buf, 1u))
    return;
  buf->data[buf->len++] = c;
}

static void json_append_u64(struct json_buf *buf, uint64_t value) {
  char tmp[24];
  size_t n = 0;
  do {
    tmp[n++] = (char)('0' + (value % 10u));
    value /= 10u;
  } while (value != 0u);
  if (!json_reserve(buf, n))
    return;
  while (n > 0u)
    buf->data[buf->len++] = tmp[--n];
}

static void json_append_i32(struct json_buf *buf, int32_t value) {
  if (value < 0) {
    json_append_char(buf, '-');
    uint64_t mag = (uint64_t)(-(int64_t)value);
    json_append_u64(buf, mag);
    return;
  }
  json_append_u64(buf, (uint64_t)value);
}

static void json_append_escaped_char(struct json_buf *buf, unsigned char ch) {
  static const char hex[16] = "0123456789abcdef";
  switch (ch) {
  case '"':
    json_append_bytes(buf, "\\\"", 2u);
    return;
  case '\\':
    json_append_bytes(buf, "\\\\", 2u);
    return;
  case '\b':
    json_append_bytes(buf, "\\b", 2u);
    return;
  case '\f':
    json_append_bytes(buf, "\\f", 2u);
    return;
  case '\n':
    json_append_bytes(buf, "\\n", 2u);
    return;
  case '\r':
    json_append_bytes(buf, "\\r", 2u);
    return;
  case '\t':
    json_append_bytes(buf, "\\t", 2u);
    return;
  default:
    break;
  }
  if (ch < 0x20u) {
    char esc[6] = {'\\', 'u', '0', '0', hex[(ch >> 4) & 0xfu], hex[ch & 0xfu]};
    json_append_bytes(buf, esc, 6u);
    return;
  }
  json_append_char(buf, (char)ch);
}

static void json_append_strn(struct json_buf *buf, const char *s, size_t n) {
  json_append_char(buf, '"');
  for (size_t i = 0; i < n; i++)
    json_append_escaped_char(buf, (unsigned char)s[i]);
  json_append_char(buf, '"');
}

static void json_append_str(struct json_buf *buf, const char *s) {
  json_append_strn(buf, s, strlen(s));
}

static void json_append_argv(struct json_buf *buf, char *const argv[]) {
  json_append_char(buf, '[');
  if (argv) {
    for (size_t i = 0; argv[i] != NULL; i++) {
      if (i > 0u)
        json_append_char(buf, ',');
      json_append_str(buf, argv[i]);
    }
  }
  json_append_char(buf, ']');
}

static void json_append_env(struct json_buf *buf, char *const envp[]) {
  json_append_char(buf, '{');
  if (envp) {
    int first = 1;
    for (size_t i = 0; envp[i] != NULL; i++) {
      const char *entry = envp[i];
      const char *eq = strchr(entry, '=');
      if (!eq)
        continue;
      if (!first)
        json_append_char(buf, ',');
      first = 0;
      json_append_strn(buf, entry, (size_t)(eq - entry));
      json_append_char(buf, ':');
      json_append_str(buf, eq + 1);
    }
  }
  json_append_char(buf, '}');
}

static int json_append_file_actions(struct json_buf *buf,
                                    const posix_spawn_file_actions_t *fa) {
  if (!fa || !fa->__actions)
    return 0;
  const struct fdop *op = (const struct fdop *)fa->__actions;
  while (op->next)
    op = op->next;
  json_append_lit(buf, ",\"fileActions\":[");
  int first = 1;
  for (; op != NULL; op = op->prev) {
    if (!first)
      json_append_char(buf, ',');
    first = 0;
    switch (op->cmd) {
    case FDOP_OPEN:
      json_append_lit(buf, "{\"kind\":\"open\",\"fd\":");
      json_append_i32(buf, op->fd);
      json_append_lit(buf, ",\"path\":");
      json_append_str(buf, op->path);
      json_append_lit(buf, ",\"oflags\":");
      json_append_u64(buf, (uint32_t)op->oflag);
      json_append_lit(buf, ",\"mode\":");
      json_append_u64(buf, (uint32_t)(op->mode & 0xffffu));
      json_append_char(buf, '}');
      break;
    case FDOP_CLOSE:
      json_append_lit(buf, "{\"kind\":\"close\",\"fd\":");
      json_append_i32(buf, op->fd);
      json_append_char(buf, '}');
      break;
    case FDOP_DUP2:
      json_append_lit(buf, "{\"kind\":\"dup2\",\"oldFd\":");
      json_append_i32(buf, op->srcfd);
      json_append_lit(buf, ",\"newFd\":");
      json_append_i32(buf, op->fd);
      json_append_char(buf, '}');
      break;
    case FDOP_CHDIR:
      json_append_lit(buf, "{\"kind\":\"chdir\",\"path\":");
      json_append_str(buf, op->path);
      json_append_char(buf, '}');
      break;
    case FDOP_FCHDIR:
      json_append_lit(buf, "{\"kind\":\"fchdir\",\"fd\":");
      json_append_i32(buf, op->fd);
      json_append_char(buf, '}');
      break;
    case FDOP_CLOSEFROM:
      json_append_lit(buf, "{\"kind\":\"closefrom\",\"lowFd\":");
      json_append_i32(buf, op->fd);
      json_append_char(buf, '}');
      break;
    default:
      return EINVAL;
    }
  }
  json_append_char(buf, ']');
  return 0;
}

static char *current_process_cwd(int *oom) {
  *oom = 0;
  size_t cap = 256u;
  for (;;) {
    char *buf = malloc(cap);
    if (!buf) {
      *oom = 1;
      return NULL;
    }
    if (getcwd(buf, cap) != NULL && buf[0] == '/')
      return buf;
    int err = errno;
    free(buf);
    if (err == ENOMEM) {
      *oom = 1;
      return NULL;
    }
    if (err != ERANGE || cap >= 65536u)
      return NULL;
    cap *= 2u;
  }
}

static void reap_failed_spawn(int32_t child) {
  for (;;) {
    struct waffle_waitid_result raw;
    int32_t rc = __waffle_rp_waitid(P_PID, child, WEXITED, &raw);
    if (rc == 0 || rc != -EINTR)
      return;
  }
}

static int finish_spawn_status(int32_t child, int32_t st, pid_t *pid) {
  __waffle_rp_release_start_status(child);
  if (st == 0 || st == -ECANCELED) {
    if (pid)
      *pid = child;
    return 0;
  }
  if (st > 0) {
    reap_failed_spawn(child);
    return (int)st;
  }
  return (int)(-st);
}

static int validate_spawn_attr(const posix_spawnattr_t *attrp) {
  if (!attrp)
    return 0;
  const int unsupported = POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSID;
  const int supported = POSIX_SPAWN_RESETIDS | POSIX_SPAWN_SETSIGDEF |
                        POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_USEVFORK;
  if ((attrp->__flags & unsupported) != 0)
    return ENOSYS;
  if ((attrp->__flags & ~(unsupported | supported)) != 0)
    return EINVAL;
  return 0;
}

static int spawn_with_cwd(pid_t *restrict pid, const char *restrict path,
                          const posix_spawn_file_actions_t *file_actions,
                          const posix_spawnattr_t *restrict attrp,
                          char *const argv[restrict],
                          char *const envp[restrict], const char *cwd,
                          const char *search_path) {
  if (!path || path[0] == '\0')
    return ENOENT;
  int attr_err = validate_spawn_attr(attrp);
  if (attr_err != 0)
    return attr_err;
  int32_t job = __waffle_rp_job_of(0);
  if (job <= 0)
    job = 0;
  struct json_buf buf = {0};
  json_append_lit(&buf, "{\"executable\":");
  json_append_str(&buf, path);
  json_append_lit(&buf, ",\"argv\":");
  json_append_argv(&buf, argv);
  json_append_lit(&buf, ",\"env\":");
  json_append_env(&buf, envp);
  json_append_lit(&buf, ",\"cwd\":");
  json_append_str(&buf, cwd);
  json_append_lit(&buf, ",\"job\":");
  json_append_i32(&buf, job);
  json_append_lit(&buf, ",\"exactDescriptors\":true,\"observeStart\":true");
  if (search_path != NULL) {
    json_append_lit(&buf, ",\"searchPath\":");
    json_append_str(&buf, search_path);
  }
  int fa_err = json_append_file_actions(&buf, file_actions);
  if (fa_err != 0) {
    free(buf.data);
    return fa_err;
  }
  if (attrp && (attrp->__flags & POSIX_SPAWN_SETSIGMASK) != 0) {
    json_append_lit(&buf, ",\"signalMask\":\"");
    json_append_u64(&buf, __waffle_application_sigset(&attrp->__mask));
    json_append_char(&buf, '"');
  }
  if (attrp && (attrp->__flags & POSIX_SPAWN_SETSIGDEF) != 0) {
    json_append_lit(&buf, ",\"signalDefault\":\"");
    json_append_u64(&buf, __waffle_application_sigset(&attrp->__def));
    json_append_char(&buf, '"');
  }
  json_append_char(&buf, '}');
  if (buf.oom || buf.len > UINT32_MAX) {
    free(buf.data);
    return ENOMEM;
  }
  int32_t child = __waffle_rp_spawn(buf.data, (uint32_t)buf.len);
  free(buf.data);
  if (child < 0)
    return (int)(-child);
  for (;;) {
    int32_t st = __waffle_rp_start_status(child);
    if (st != -EAGAIN)
      return finish_spawn_status(child, st, pid);
    struct poll_subscription sub = {RP_POLL_CHILD_START, (uint32_t)child, 0};
    struct poll_event ev;
    int32_t ready = __waffle_rp_poll(&sub, 1u, -1, &ev);
    if (ready == 0 || ready == -EINTR)
      continue;
    if (ready < 0) {
      int32_t recheck = __waffle_rp_start_status(child);
      if (recheck != -EAGAIN)
        return finish_spawn_status(child, recheck, pid);
      __waffle_rp_release_start_status(child);
      return (int)(-ready);
    }
  }
}

int posix_spawn(pid_t *restrict pid, const char *restrict path,
                const posix_spawn_file_actions_t *file_actions,
                const posix_spawnattr_t *restrict attrp,
                char *const argv[restrict], char *const envp[restrict]) {
  int saved_errno = errno;
  int oom = 0;
  char *cwd = current_process_cwd(&oom);
  if (oom) {
    errno = saved_errno;
    return ENOMEM;
  }
  int err = spawn_with_cwd(pid, path, file_actions, attrp, argv, envp,
                           cwd ? cwd : "/", NULL);
  free(cwd);
  errno = saved_errno;
  return err;
}

static const char default_search_path[] = "/bin:/usr/bin";

// Only standard posix_spawnp passes NULL here to request the caller's PATH.
static int spawnp(pid_t *restrict pid, const char *restrict file,
                  const posix_spawn_file_actions_t *file_actions,
                  const posix_spawnattr_t *restrict attrp,
                  char *const argv[restrict], char *const envp[restrict],
                  const char *explicit_path) {
  int saved_errno = errno;
  if (!file || file[0] == '\0') {
    errno = saved_errno;
    return ENOENT;
  }
  int attr_err = validate_spawn_attr(attrp);
  if (attr_err != 0) {
    errno = saved_errno;
    return attr_err;
  }
  int oom = 0;
  char *cwd = current_process_cwd(&oom);
  if (oom) {
    errno = saved_errno;
    return ENOMEM;
  }
  const char *search_path = NULL;
  if (strchr(file, '/') == NULL) {
    search_path = explicit_path ? explicit_path : getenv("PATH");
    if (!search_path)
      search_path = default_search_path;
  }
  int err = spawn_with_cwd(pid, file, file_actions, attrp, argv, envp,
                           cwd ? cwd : "/", search_path);
  free(cwd);
  errno = saved_errno;
  return err;
}

int posix_spawnp(pid_t *restrict pid, const char *restrict file,
                 const posix_spawn_file_actions_t *file_actions,
                 const posix_spawnattr_t *restrict attrp,
                 char *const argv[restrict], char *const envp[restrict]) {
  return spawnp(pid, file, file_actions, attrp, argv, envp, NULL);
}

int __waffle_spawnp_with_path(pid_t *restrict pid, const char *restrict file,
                              const posix_spawn_file_actions_t *file_actions,
                              const posix_spawnattr_t *restrict attrp,
                              char *const argv[restrict],
                              char *const envp[restrict],
                              const char *search_path) {
  return spawnp(pid, file, file_actions, attrp, argv, envp,
                search_path ? search_path : default_search_path);
}

int execve(const char *path, char *const argv[], char *const envp[]) {
  if (!path || path[0] == '\0') {
    errno = ENOENT;
    return -1;
  }
  int oom = 0;
  char *cwd = current_process_cwd(&oom);
  if (oom) {
    errno = ENOMEM;
    return -1;
  }
  struct json_buf buf = {0};
  json_append_lit(&buf, "{\"executable\":");
  json_append_str(&buf, path);
  json_append_lit(&buf, ",\"argv\":");
  json_append_argv(&buf, argv);
  json_append_lit(&buf, ",\"env\":");
  json_append_env(&buf, envp);
  json_append_lit(&buf, ",\"cwd\":");
  json_append_str(&buf, cwd ? cwd : "/");
  json_append_lit(&buf, ",\"exactDescriptors\":true}");
  free(cwd);
  if (buf.oom || buf.len > UINT32_MAX) {
    free(buf.data);
    errno = ENOMEM;
    return -1;
  }
  int32_t res = __waffle_rp_exec(buf.data, (uint32_t)buf.len);
  if (res > 0 && __waffle_fork_longjmp)
    __waffle_fork_longjmp();
  free(buf.data);
  if (res < 0)
    return fail(res);
  errno = EIO;
  return -1;
}

int execvp(const char *file, char *const argv[]) {
  if (!file || file[0] == '\0') {
    errno = ENOENT;
    return -1;
  }
  if (strchr(file, '/') != NULL)
    return execve(file, argv, environ);
  const char *path_env = getenv("PATH");
  if (!path_env)
    path_env = default_search_path;
  size_t file_len = strlen(file);
  int seen_eacces = 0;
  const char *p = path_env;
  for (;;) {
    const char *sep = strchr(p, ':');
    size_t dir_len = sep ? (size_t)(sep - p) : strlen(p);
    int need_slash = dir_len > 0u && p[dir_len - 1u] != '/';
    if (dir_len > SIZE_MAX - file_len - 2u) {
      errno = ENAMETOOLONG;
      return -1;
    }
    char *cand = malloc(dir_len + (size_t)need_slash + file_len + 1u);
    if (!cand) {
      errno = ENOMEM;
      return -1;
    }
    size_t pos = 0;
    if (dir_len > 0u) {
      memcpy(cand, p, dir_len);
      pos = dir_len;
      if (need_slash)
        cand[pos++] = '/';
    }
    memcpy(cand + pos, file, file_len + 1u);
    execve(cand, argv, environ);
    int err = errno;
    free(cand);
    if (err == EACCES) {
      seen_eacces = 1;
    } else if (err != ENOENT && err != ENOTDIR) {
      errno = err;
      return -1;
    }
    if (!sep)
      break;
    p = sep + 1;
  }
  errno = seen_eacces ? EACCES : ENOENT;
  return -1;
}

// musl's exec wrappers, built here beside the execve and execvp they call, so a
// link without waffle-process.o gets no exec function at all instead of an
// execv that cannot resolve execve.
#include "../../libc-top-half/musl/src/process/execl.c"
#include "../../libc-top-half/musl/src/process/execle.c"
#include "../../libc-top-half/musl/src/process/execlp.c"
#include "../../libc-top-half/musl/src/process/execv.c"

pid_t wait4(pid_t pid, int *status, int options, struct rusage *usage) {
  pid_t rc = waitpid(pid, status, options);
  if (rc > 0 && usage)
    memset(usage, 0, sizeof *usage);
  return rc;
}

pid_t wait3(int *status, int options, struct rusage *usage) {
  return wait4(-1, status, options, usage);
}
