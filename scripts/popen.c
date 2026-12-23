// popen and pclose against stand-in kernel calls. Wasmtime has no processes or pipes, so the
// guest wraps runtime_proc's pipe2, spawn, waitid and fd_cloexec. A "pipe" is a
// pair of descriptors on one file in the preopened directory, and a "child" is the command the
// spawn request names, run by the stand-in: "echo hello" writes to its stdout pipe while it is
// spawned, "cat" reads its stdin pipe when it is waited for, and "exit N" exits with N.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wasi/api.h>
#include <wasi/waffle_process.h>
#include <wasi/waffle_start.h>
#include <wasi/version.h>

#include "../libc-top-half/musl/src/process/fdop.h"

enum {
  PREOPEN_FD = 3,
  MAX_FDS = 64,
  MAX_PIPES = 16,
  MAX_CHILDREN = 16,
  FIRST_PID = 100,
  NAME_SIZE = 32,
  MAX_ACTIONS = 16,
  CAPTURE_SIZE = 256,
  RP_CLOEXEC = 1,
  EXIT_STATUS = 3,
};

static const __wasi_rights_t pipe_rights =
    __WASI_RIGHTS_FD_READ | __WASI_RIGHTS_FD_WRITE | __WASI_RIGHTS_FD_SEEK |
    __WASI_RIGHTS_FD_TELL | __WASI_RIGHTS_FD_FDSTAT_SET_FLAGS |
    __WASI_RIGHTS_FD_FILESTAT_GET;

struct child {
  char command[NAME_SIZE];
  int stdin_pipe;
  int status;
};

static int failures;
static int cloexec[MAX_FDS];
static int pipe_of_fd[MAX_FDS];
static int pipes, children, spawns, interrupted_waits;
static int32_t last_pipe[2];
static int stdin_free;
static struct child child_table[MAX_CHILDREN];
static struct fdop actions[MAX_ACTIONS];
static int last_actions;
static char captured[CAPTURE_SIZE];
static int32_t spawn_error;

static void check(const char *what, int ok) {
  if (ok)
    return;
  printf("FAIL %s (errno %d)\n", what, errno);
  failures++;
}

static void pipe_name(int index, char name[NAME_SIZE]) {
  snprintf(name, NAME_SIZE, "pipe%d", index);
}

static int open_pipe_file(int index, __wasi_oflags_t oflags, __wasi_fd_t *fd) {
  char name[NAME_SIZE];
  pipe_name(index, name);
  return __wasi_path_open(PREOPEN_FD, 0, name, oflags, pipe_rights,
                          pipe_rights, 0, fd);
}

// After the guest gives up stdin, pipe2's lowest free descriptor is fd 0, so the read end goes
// there. Wasmtime cannot place a descriptor in a free slot, so it replaces the guest's stdin.
static int take_stdin(__wasi_fd_t *fd) {
  if (!stdin_free)
    return 0;
  stdin_free = 0;
  if (__wasi_fd_renumber(*fd, STDIN_FILENO) != 0)
    return -1;
  *fd = STDIN_FILENO;
  return 0;
}

int32_t __wrap___waffle_rp_pipe2(int32_t *fds, uint32_t flags) {
  __wasi_fd_t reader, writer;
  int index = pipes++;
  if (index >= MAX_PIPES)
    return -EMFILE;
  if (open_pipe_file(index, __WASI_OFLAGS_CREAT | __WASI_OFLAGS_TRUNC,
                     &reader) != 0 ||
      take_stdin(&reader) != 0)
    return -EIO;
  if (open_pipe_file(index, 0, &writer) != 0)
    return -EIO;
  if (reader >= MAX_FDS || writer >= MAX_FDS)
    return -EMFILE;
  fds[0] = reader;
  fds[1] = writer;
  cloexec[reader] = cloexec[writer] = (flags & RP_CLOEXEC) != 0;
  pipe_of_fd[reader] = pipe_of_fd[writer] = index;
  last_pipe[0] = reader;
  last_pipe[1] = writer;
  return 0;
}

int32_t __wrap___waffle_rp_fd_cloexec(uint32_t fd, int32_t mode) {
  if (fd >= MAX_FDS)
    return -EBADF;
  if (mode == WAFFLE_CLOEXEC_QUERY)
    return cloexec[fd] ? FD_CLOEXEC : 0;
  cloexec[fd] = mode == WAFFLE_CLOEXEC_SET;
  return 0;
}

// The descriptor the request's dup2 action installs at target, or -1.
static int dup2_source(int target) {
  for (int i = 0; i < last_actions; i++)
    if (actions[i].cmd == FDOP_DUP2 && actions[i].fd == target)
      return actions[i].srcfd;
  return -1;
}

static int run_child(struct child *c) {
  int out = dup2_source(STDOUT_FILENO);
  c->stdin_pipe = -1;
  c->status = 0;
  if (strcmp(c->command, "echo hello") == 0) {
    // The stand-in kernel writes for the child, so a pending cancel never reaches it.
    static const char line[] = "hello\n";
    __wasi_ciovec_t iov = {(const uint8_t *)line, sizeof line - 1};
    size_t wrote = 0;
    if (out < 0 || __wasi_fd_write(out, &iov, 1, &wrote) != 0 || wrote != sizeof line - 1)
      return -EIO;
    return 0;
  }
  if (strcmp(c->command, "cat") == 0) {
    int in = dup2_source(STDIN_FILENO);
    if (in < 0)
      return -EINVAL;
    c->stdin_pipe = pipe_of_fd[in];
    return 0;
  }
  if (sscanf(c->command, "exit %d", &c->status) == 1)
    return 0;
  return -ENOENT;
}

// The kernel copies what the request points to before the call returns.
static int copy_actions(const struct fdop *newest) {
  last_actions = 0;
  for (const struct fdop *op = newest; op; op = op->next) {
    if (last_actions == MAX_ACTIONS)
      return -E2BIG;
    actions[last_actions++] = *op;
  }
  return 0;
}

int32_t __wrap___waffle_rp_spawn(const struct waffle_spawn *request, uint32_t size) {
  spawns++;
  if (size != sizeof *request)
    return -EINVAL;
  if (children >= MAX_CHILDREN || copy_actions(request->actions) != 0)
    return -E2BIG;
  if (spawn_error)
    return spawn_error;
  char *const *argv = request->exec.argv;
  if (strcmp(request->exec.path, "/bin/sh") != 0 || request->search_path ||
      request->exec.envp != environ || strcmp(argv[0], "sh") != 0 ||
      strcmp(argv[1], "-c") != 0 || argv[3])
    return -EINVAL;
  struct child *c = &child_table[children];
  if (strlen(argv[2]) >= NAME_SIZE)
    return -EINVAL;
  strcpy(c->command, argv[2]);
  int result = run_child(c);
  if (result < 0)
    return result;
  return FIRST_PID + children++;
}

// The child reads all of its stdin pipe, which the parent has closed by now.
static void drain_stdin(const struct child *c) {
  __wasi_fd_t fd;
  size_t got = 0;
  if (c->stdin_pipe < 0 || open_pipe_file(c->stdin_pipe, 0, &fd) != 0)
    return;
  __wasi_iovec_t iov = {(uint8_t *)captured, sizeof captured - 1};
  if (__wasi_fd_read(fd, &iov, 1, &got) == 0)
    captured[got] = '\0';
  (void)__wasi_fd_close(fd);
}

struct wait_result {
  int32_t pid, code, status, uid, signo;
};

int32_t __wrap___waffle_rp_waitid(int32_t idtype, int32_t id, int32_t options,
                                  void *out) {
  struct wait_result *result = out;
  (void)options;
  if (idtype != P_PID || id < FIRST_PID || id >= FIRST_PID + children)
    return -ECHILD;
  if (interrupted_waits++ == 0)
    return -EINTR;
  const struct child *c = &child_table[id - FIRST_PID];
  drain_stdin(c);
  *result = (struct wait_result){id, CLD_EXITED, c->status, 0, SIGCHLD};
  return 0;
}

static int is_open(int fd) {
  __wasi_fdstat_t stat;
  return __wasi_fd_fdstat_get(fd, &stat) == 0;
}

static int closes(int fd) {
  for (int i = 0; i < last_actions; i++)
    if (actions[i].cmd == FDOP_CLOSE && actions[i].fd == fd)
      return 1;
  return 0;
}

static int close_actions(void) {
  int count = 0;
  for (int i = 0; i < last_actions; i++)
    count += actions[i].cmd == FDOP_CLOSE;
  return count;
}

static void read_mode(void) {
  char line[NAME_SIZE] = "";
  FILE *f = popen("echo hello", "r");
  check("popen r", f != NULL);
  if (!f)
    return;
  int reader = fileno(f);
  int writer = dup2_source(STDOUT_FILENO);
  check("r installs the write end as stdout", writer >= 0 && writer != reader);
  check("r closes the child's end in the parent", !is_open(writer));
  check("r clears close-on-exec without e", fcntl(reader, F_GETFD) == 0);
  check("r reads the child's output", fgets(line, sizeof line, f) && !strcmp(line, "hello\n"));
  check("r pclose status 0", pclose(f) == 0);
  check("r pclose closes the stream", !is_open(reader));
}

static void write_mode(void) {
  FILE *f = popen("cat", "w");
  check("popen w", f != NULL);
  if (!f)
    return;
  int reader = dup2_source(STDIN_FILENO);
  check("w installs the read end as stdin", reader >= 0 && reader != fileno(f));
  check("w closes the child's end in the parent", !is_open(reader));
  check("w writes", fputs("to the child\n", f) >= 0);
  check("w pclose status 0", pclose(f) == 0);
  check("w the child read its stdin", !strcmp(captured, "to the child\n"));
}

static void exit_status(void) {
  FILE *f = popen("exit 3", "r");
  check("popen exit 3", f != NULL);
  if (!f)
    return;
  int status = pclose(f);
  check("pclose reports exit 3", WIFEXITED(status) && WEXITSTATUS(status) == EXIT_STATUS);
}

static void close_on_exec(void) {
  FILE *f = popen("echo hello", "re");
  check("popen re", f != NULL);
  if (!f)
    return;
  check("re keeps close-on-exec", fcntl(fileno(f), F_GETFD) == FD_CLOEXEC);
  check("re pclose", pclose(f) == 0);
}

static void concurrent(void) {
  FILE *first = popen("cat", "w");
  check("popen first", first != NULL);
  if (!first)
    return;
  check("first is inheritable", fcntl(fileno(first), F_GETFD) == 0);
  FILE *second = popen("echo hello", "r");
  check("popen second", second != NULL);
  if (!second)
    return;
  check("second child closes the first stream", closes(fileno(first)));
  check("second child keeps its own pipe",
        !closes(dup2_source(STDOUT_FILENO)));
  check("first pclose", pclose(first) == 0);
  FILE *third = popen("echo hello", "r");
  check("popen third", third != NULL);
  if (!third)
    return;
  check("third child closes the open second stream", closes(fileno(second)));
  check("third child no longer closes the first stream", close_actions() == 1);
  check("second pclose", pclose(second) == 0);
  check("third pclose", pclose(third) == 0);
}

static void failures_leave_nothing(void) {
  int before = spawns;
  errno = 0;
  check("bad mode fails with EINVAL", !popen("cat", "x") && errno == EINVAL);
  check("bad mode never spawns", spawns == before);

  int pipes_before = pipes;
  spawn_error = -ENOENT;
  errno = 0;
  check("failed spawn returns NULL with its error", !popen("cat", "w") && errno == ENOENT);
  spawn_error = 0;
  check("failed spawn opened a pipe", pipes == pipes_before + 1);
  check("failed spawn closes both ends", !is_open(last_pipe[0]) && !is_open(last_pipe[1]));
}

// With stdin given up, the pipe's read end is fd 0, so mode w's dup2 names fd 0 as both source
// and target. The request must keep it, since the kernel clears close-on-exec when it applies it,
// and the parent still closes its copy.
static void closed_stdin(void) {
  stdin_free = 1;
  FILE *f = popen("cat", "w");
  check("popen w with stdin closed", f != NULL);
  if (!f)
    return;
  check("the read end takes fd 0", last_pipe[0] == STDIN_FILENO);
  check("the child installs fd 0 as itself",
        dup2_source(STDIN_FILENO) == STDIN_FILENO);
  check("the parent closes fd 0", !is_open(STDIN_FILENO));
  check("w writes with stdin closed", fputs("through fd 0\n", f) >= 0);
  check("w pclose with stdin closed", pclose(f) == 0);
  check("the child read fd 0", !strcmp(captured, "through fd 0\n"));
}

#ifdef __wasi_pthread_exit__
// Stand-ins for pthread_cancel.o's hooks: a cancel is pending while cancel_pending is set, and
// acting on it counts instead of exiting the thread. popen and pclose are not cancellation
// points, as in musl, so their closes and wait must finish under a pending cancel.
static int cancel_marker, cancel_pending, cancel_acted;

int __waffle_cancel_mark(int marker) {
  int previous = cancel_marker;
  cancel_marker = marker;
  return previous;
}

int __waffle_cancel_requested(void) { return cancel_marker && cancel_pending; }

int __waffle_cancel_leave(int outer, int error) {
  cancel_marker = outer;
  if (outer || error != EINTR || !cancel_pending)
    return error;
  cancel_acted++;
  return ECANCELED;
}

void __testcancel(void) {
  if (cancel_pending)
    cancel_acted++;
}

static void pending_cancel(void) {
  char line[NAME_SIZE] = "";
  int status;
  cancel_pending = 1;
  FILE *f = popen("echo hello", "r");
  check("popen under a pending cancel", f != NULL);
  if (!f)
    return;
  check("read under a pending cancel", fgets(line, sizeof line, f) && !strcmp(line, "hello\n"));
  check("pclose under a pending cancel", pclose(f) == 0);
  check("popen and pclose never act on a pending cancel", cancel_acted == 0);
  errno = 0;
  check("waitpid acts on a pending cancel",
        waitpid(FIRST_PID, &status, 0) == -1 && errno == ECANCELED && cancel_acted == 1);
  cancel_pending = 0;
}
#endif

int main(void) {
  read_mode();
  write_mode();
  exit_status();
  close_on_exec();
  concurrent();
  failures_leave_nothing();
  closed_stdin();
#ifdef __wasi_pthread_exit__
  pending_cancel();
#endif
  check("pclose retried an interrupted wait", interrupted_waits > 1);
  if (failures)
    return 1;
  puts("popen ok");
  return 0;
}
