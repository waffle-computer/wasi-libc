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
#include <paths.h>
#include <signal.h>
#include <spawn.h>
#include <stddef.h>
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
#include <wasi/waffle_start.h>
#include "../../libc-top-half/musl/src/process/fdop.h"
#include "pthread_impl.h"

#define RUNTIME_PROC(name)                                                     \
  __attribute__((import_module("runtime_proc"), import_name(name)))

#define RUNTIME_FS(name)                                                       \
  __attribute__((import_module("runtime_fs"), import_name(name)))

RUNTIME_FS("chdir") extern uint32_t
    __waffle_runtime_fs_chdir(const char *path, uint32_t path_len);
RUNTIME_FS("fchdir") extern uint32_t __waffle_runtime_fs_fchdir(uint32_t fd);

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

_Static_assert(offsetof(struct fdop, cmd) == 8 && offsetof(struct fdop, fd) == 12 &&
                   offsetof(struct fdop, srcfd) == 16 &&
                   offsetof(struct fdop, oflag) == 20 &&
                   offsetof(struct fdop, mode) == 24 &&
                   offsetof(struct fdop, path) == 28,
               "the kernel reads struct fdop");
RUNTIME_PROC("children_cpu_time") extern int32_t
    __waffle_rp_children_cpu_time(uint64_t *nanoseconds);
RUNTIME_PROC("spawn") extern int32_t
    __waffle_rp_spawn(const struct waffle_spawn *request, uint32_t size);
RUNTIME_PROC("exec") extern int32_t
    __waffle_rp_exec(const struct waffle_exec *request, uint32_t size);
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

// The kernel resolves absolute names and those relative to the working
// directory, so this program needs no list of preopened folders. These three
// take the place of the versions in chdir.c and preopens.c, which would link
// the list, and close and dup2 would then keep it up to date under its lock.
int __wasilibc_resolve_paths(struct __wasilibc_path *first,
                             struct __wasilibc_path *second) {
  if (!*first->name || (second && !*second->name)) {
    errno = ENOENT;
    return -1;
  }
  if (*first->name == '/')
    first->fd = AT_FDCWD;
  if (second && *second->name == '/')
    second->fd = AT_FDCWD;
  return 0;
}

static int directory_result(uint32_t error) {
  if (error == 0)
    return 0;
  errno = error;
  return -1;
}

int chdir(const char *path) {
  return directory_result(__waffle_runtime_fs_chdir(path, strlen(path)));
}

int fchdir(int fd) {
  if (fd < 0) {
    errno = EBADF;
    return -1;
  }
  return directory_result(__waffle_runtime_fs_fchdir(fd));
}

// runtime_proc flag bits (docs/host-abi.md, "Descriptor flags").
#define RP_CLOEXEC 1u
#define RP_DUP_EXACT 2u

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

// The CPU time of the children that were waited for. Returns 0 or an error.
// getrusage and times reach it weakly.
int __waffle_children_cpu_time_hook(uint64_t *nanoseconds) {
  return __waffle_rp_children_cpu_time(nanoseconds);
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

// Waffle's own option, WUSAGE: the result goes on with the time the child has
// run, in nanoseconds, together with the children it has waited for.
#define WAFFLE_WUSAGE 0x02000000

struct waffle_waitid_usage {
  struct waffle_waitid_result child;
  uint64_t cpu_time;
};

_Static_assert(sizeof(struct waffle_waitid_usage) == 32 &&
                   offsetof(struct waffle_waitid_usage, cpu_time) == 24,
               "waffle_waitid_usage must be 32 bytes, with cpu_time at 24");

// Linux's options that change nothing here, so the kernel isn't asked. Every
// child is an ordinary one, which __WALL includes. __WNOTHREAD leaves out the
// children of other threads: without threads there are none, and with them the
// kernel can't tell, so there it stays EINVAL.
#ifdef _REENTRANT
#define WAIT_NO_EFFECT __WALL
#else
#define WAIT_NO_EFFECT (__WALL | __WNOTHREAD)
#endif

// What the kernel may see from waitid's caller. WAFFLE_WUSAGE isn't here: its
// result is longer than the one waitid has room for.
#define WAITID_OPTIONS (WEXITED | WSTOPPED | WCONTINUED | WNOHANG | WNOWAIT)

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
  options &= ~WAIT_NO_EFFECT;
  if ((options & ~WAITID_OPTIONS) != 0)
    return fail(-EINVAL);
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

// `cpu_time` may be null. It is written only when a child was ready.
static pid_t waitpid_point(pid_t pid, int *status, int options,
                           uint64_t *cpu_time) {
  options &= ~WAIT_NO_EFFECT;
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
      WEXITED | (options & (WNOHANG | WUNTRACED | WCONTINUED)) |
      (cpu_time ? WAFFLE_WUSAGE : 0);
  struct waffle_waitid_usage raw;
  int32_t rc = WAFFLE_CANCEL_WINDOW(
      -EINTR, __waffle_rp_waitid(idtype, id, wait_options, &raw));
  if (rc < 0)
    return fail(rc);
  if (raw.child.pid == 0)
    return 0;
  int decoded;
  if (waitid_status(&raw.child, &decoded) < 0)
    return -1;
  if (status)
    *status = decoded;
  if (cpu_time)
    *cpu_time = raw.cpu_time;
  return (pid_t)raw.child.pid;
}

pid_t waitpid(pid_t pid, int *status, int options) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      waitpid_point(pid, status, options, NULL));
}

pid_t __waitpid_nocancel(pid_t pid, int *status, int options) {
  return waitpid_point(pid, status, options, NULL);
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

// What the kernel does for the child before the file actions.
#define SPAWN_KERNEL_FLAGS                                                     \
  (POSIX_SPAWN_RESETIDS | POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSID)

static int spawn(pid_t *restrict pid, const char *restrict path,
                 const posix_spawn_file_actions_t *file_actions,
                 const posix_spawnattr_t *restrict attrp,
                 char *const argv[restrict], char *const envp[restrict],
                 const char *search_path) {
  if (!path || path[0] == '\0')
    return ENOENT;
  struct waffle_spawn request = {
      .exec = {path, argv, envp},
      .search_path = search_path,
      .actions = file_actions ? file_actions->__actions : NULL,
  };
  uint64_t mask, defaults;
  if (attrp && (attrp->__flags & POSIX_SPAWN_SETSIGMASK) != 0) {
    mask = __waffle_application_sigset(&attrp->__mask);
    request.signal_mask = &mask;
  }
  if (attrp && (attrp->__flags & POSIX_SPAWN_SETSIGDEF) != 0) {
    defaults = __waffle_application_sigset(&attrp->__def);
    request.signal_default = &defaults;
  }
  if (attrp) {
    request.flags = attrp->__flags & SPAWN_KERNEL_FLAGS;
    request.process_group = attrp->__pgrp;
  }
  // The answer comes once the child's program has started or failed to.
  int32_t child = __waffle_rp_spawn(&request, sizeof request);
  if (child < 0)
    return (int)(-child);
  if (pid)
    *pid = child;
  return 0;
}

int posix_spawn(pid_t *restrict pid, const char *restrict path,
                const posix_spawn_file_actions_t *file_actions,
                const posix_spawnattr_t *restrict attrp,
                char *const argv[restrict], char *const envp[restrict]) {
  return spawn(pid, path, file_actions, attrp, argv, envp, NULL);
}

static const char default_search_path[] = "/bin:/usr/bin";

// Only standard posix_spawnp passes NULL here to request the caller's PATH.
static int spawnp(pid_t *restrict pid, const char *restrict file,
                  const posix_spawn_file_actions_t *file_actions,
                  const posix_spawnattr_t *restrict attrp,
                  char *const argv[restrict], char *const envp[restrict],
                  const char *explicit_path) {
  const char *search_path = NULL;
  if (file && strchr(file, '/') == NULL) {
    search_path = explicit_path ? explicit_path : getenv("PATH");
    if (!search_path)
      search_path = default_search_path;
  }
  return spawn(pid, file, file_actions, attrp, argv, envp, search_path);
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
  const struct waffle_exec request = {path, argv, envp};
  int32_t res = __waffle_rp_exec(&request, sizeof request);
  if (res > 0 && __waffle_fork_longjmp)
    __waffle_fork_longjmp();
  if (res < 0)
    return fail(res);
  errno = EIO;
  return -1;
}

#ifndef _REENTRANT
__attribute__((__weak__)) extern unsigned char __stack_high;
__attribute__((__weak__)) extern unsigned char __stack_low;
#endif

// What a list of arguments leaves free, for execve and for a signal handler.
#define STACK_RESERVE 4096

// How many pointers still fit on the calling thread's stack. A program may run
// on a stack of its own making, which has no known end, and is trusted then.
static size_t pointers_that_fit(void) {
#ifdef _REENTRANT
  pthread_t self = __pthread_self();
  uintptr_t high = (uintptr_t)self->stack, low = high - self->stack_size;
#else
  uintptr_t high = (uintptr_t)&__stack_high, low = (uintptr_t)&__stack_low;
#endif
  uintptr_t here = (uintptr_t)__builtin_frame_address(0);
  if (here <= low || here > high)
    return SIZE_MAX;
  size_t left = here - low;
  return left > STACK_RESERVE ? (left - STACK_RESERVE) / sizeof(char *) : 0;
}

// Runs a file that the kernel can't start as a script of the shell, with
// glibc's arguments: the shell, the file, and what followed the first argument.
// The list is on the stack, because this may be the child of a fork or a vfork,
// which can't allocate. A stack here is much smaller than on Linux, so a list
// that doesn't fit is E2BIG, as one that is too long for the kernel.
static void exec_script(const char *file, char *const argv[],
                        char *const envp[]) {
  size_t count = 0;
  while (argv && argv[count])
    count++;
  size_t rest = count > 1 ? count - 1 : 0;
  size_t length = rest + 3; // the shell, the file and the end
  if (length > pointers_that_fit()) {
    errno = E2BIG;
    return;
  }
  const char *list[length];
  list[0] = _PATH_BSHELL;
  list[1] = file;
  if (rest)
    memcpy(list + 2, argv + 1, rest * sizeof *list);
  list[length - 1] = NULL;
  execve(_PATH_BSHELL, (char *const *)list, envp);
}

static void exec_file(const char *path, char *const argv[],
                      char *const envp[]) {
  execve(path, argv, envp);
  if (errno == ENOEXEC)
    exec_script(path, argv, envp);
}

// Tries one entry of PATH. The name is built on the stack, because the child of
// a vfork would leave an allocation behind in its parent's memory.
static void exec_in(const char *dir, size_t dir_len, const char *file,
                    char *const argv[], char *const envp[]) {
  size_t file_len = strlen(file);
  char path[dir_len + file_len + 2];
  memcpy(path, dir, dir_len);
  if (dir_len > 0 && dir[dir_len - 1] != '/')
    path[dir_len++] = '/';
  memcpy(path + dir_len, file, file_len + 1);
  exec_file(path, argv, envp);
}

static int search_and_exec(const char *file, char *const argv[], char *const envp[]) {
  if (!file || file[0] == '\0') {
    errno = ENOENT;
    return -1;
  }
  if (strchr(file, '/') != NULL) {
    exec_file(file, argv, envp);
    return -1;
  }
  if (strlen(file) > NAME_MAX) {
    errno = ENAMETOOLONG;
    return -1;
  }
  const char *dir = getenv("PATH");
  if (!dir)
    dir = default_search_path;
  int seen_eacces = 0;
  errno = ENOENT;
  for (;;) {
    size_t dir_len = strcspn(dir, ":");
    // As in musl, an entry that is too long for a path is passed over.
    if (dir_len < PATH_MAX)
      exec_in(dir, dir_len, file, argv, envp);
    if (errno == EACCES)
      seen_eacces = 1;
    else if (errno != ENOENT && errno != ENOTDIR)
      return -1;
    if (dir[dir_len] == '\0')
      break;
    dir += dir_len + 1;
  }
  // As on Linux: a file that may not run, or else what the last entry said.
  if (seen_eacces)
    errno = EACCES;
  return -1;
}

// Weak as in musl, so that a program can define an execvpe of its own.
__attribute__((__weak__, __alias__("search_and_exec")))
int execvpe(const char *file, char *const argv[], char *const envp[]);

int execvp(const char *file, char *const argv[]) {
  return search_and_exec(file, argv, environ);
}

// musl's exec wrappers, built here beside the execve and execvp they call, so a
// link without waffle-process.o gets no exec function at all instead of an
// execv that cannot resolve execve.
#include "../../libc-top-half/musl/src/process/execl.c"
#include "../../libc-top-half/musl/src/process/execle.c"
#include "../../libc-top-half/musl/src/process/execlp.c"
#include "../../libc-top-half/musl/src/process/execv.c"

#define NSEC_PER_SEC 1000000000
#define NSEC_PER_USEC 1000

pid_t wait4(pid_t pid, int *status, int options, struct rusage *usage) {
  uint64_t cpu_time = 0;
  int outer = __waffle_cancel_point_enter();
  pid_t rc = __waffle_cancel_point_finish(
      outer, waitpid_point(pid, status, options, usage ? &cpu_time : NULL));
  // As getrusage does: all of it is user time.
  if (rc > 0 && usage)
    *usage = (struct rusage){
        .ru_utime = {
            .tv_sec = (time_t)(cpu_time / NSEC_PER_SEC),
            .tv_usec = (suseconds_t)(cpu_time % NSEC_PER_SEC / NSEC_PER_USEC),
        }};
  return rc;
}

pid_t wait3(int *status, int options, struct rusage *usage) {
  return wait4(-1, status, options, usage);
}
