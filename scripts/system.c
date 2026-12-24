// system() against stand-in kernel calls: what it starts, what it does with the signals of the
// caller meanwhile, and what it returns.
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wasi/waffle_start.h>

enum { CHILD = 100, EXIT_STATUS = 3 };
static int failures, spawns, waits;
static int32_t spawn_error;

static void check(const char *what, int ok) {
  if (ok) return;
  printf("FAIL %s (errno %d)\n", what, errno);
  failures++;
}

// The signals themselves stay in this guest: the disposition and the mask as libc set them.
static struct sigaction actions[NSIG];
static sigset_t blocked;
int __wrap_sigaction(int sig, const struct sigaction *restrict next, struct sigaction *restrict old) {
  if (old) *old = actions[sig];
  if (next) actions[sig] = *next;
  return 0;
}
int __wrap_sigprocmask(int how, const sigset_t *restrict set, sigset_t *restrict old) {
  if (old) *old = blocked;
  for (int sig = 1; how == SIG_BLOCK && sig < NSIG; sig++)
    if (sigismember(set, sig) == 1) sigaddset(&blocked, sig);
  if (how == SIG_SETMASK) blocked = *set;
  return 0;
}
static uint64_t bit(int sig) { return UINT64_C(1) << (sig - 1); }

int32_t __wrap___waffle_rp_spawn(const struct waffle_spawn *request, uint32_t size) {
  char *const *argv = request->exec.argv;
  spawns++;
  check("the size of the record", size == sizeof *request);
  check("the shell", !strcmp(request->exec.path, "/bin/sh") && !request->search_path);
  check("its arguments", !strcmp(argv[0], "sh") && !strcmp(argv[1], "-c") && !strcmp(argv[2], "exit 3") && !argv[3]);
  check("the caller's environment", request->exec.envp == environ);
  check("the child gets the caller's mask", request->signal_mask && *request->signal_mask == bit(SIGUSR1));
  // SIGQUIT is ignored by the caller already, so the child ignores it too.
  check("the child gets back SIGINT alone", request->signal_default && *request->signal_default == bit(SIGINT));
  check("SIGINT is ignored meanwhile", actions[SIGINT].sa_handler == SIG_IGN);
  check("SIGQUIT is ignored meanwhile", actions[SIGQUIT].sa_handler == SIG_IGN);
  check("SIGCHLD waits meanwhile", sigismember(&blocked, SIGCHLD) == 1);
  return spawn_error ? spawn_error : CHILD;
}
struct wait_result {
  int32_t pid, code, status, uid, signo;
};
int32_t __wrap___waffle_rp_waitid(int32_t idtype, int32_t id, int32_t options, void *out) {
  (void)options;
  check("it waits for its child alone", idtype == P_PID && id == CHILD);
  if (waits++ == 0) return -EINTR;
  *(struct wait_result *)out = (struct wait_result){CHILD, CLD_EXITED, EXIT_STATUS, 0, SIGCHLD};
  return 0;
}

static void caller(int sig) { (void)sig; }
static void restored(void) {
  check("SIGINT has its handler again", actions[SIGINT].sa_handler == caller);
  check("SIGQUIT is ignored as before", actions[SIGQUIT].sa_handler == SIG_IGN);
  check("the mask is the caller's again", sigismember(&blocked, SIGUSR1) == 1 && sigismember(&blocked, SIGCHLD) == 0);
}

int main(void) {
  actions[SIGINT].sa_handler = caller;
  actions[SIGQUIT].sa_handler = SIG_IGN;
  sigaddset(&blocked, SIGUSR1);
  check("there is a shell", system(NULL) != 0 && spawns == 0);
  int status = system("exit 3");
  check("the status of the shell", WIFEXITED(status) && WEXITSTATUS(status) == EXIT_STATUS);
  check("an interrupted wait goes on", waits == 2);
  restored();
  spawn_error = -EAGAIN;
  errno = 0;
  check("a start that fails", system("exit 3") == -1 && errno == EAGAIN && waits == 2);
  restored();
  puts(failures ? "system FAIL" : "system ok");
  return failures != 0;
}
