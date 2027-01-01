// What a child of vfork changes of its own does not change its parent. Each
// line says what the parent finds afterwards, and Linux prints the same:
// cc scripts/vfork-state.c.
//
// The same program runs in three ways:
// - on Linux and in Waffle, where the child is a process;
// - with -DFAKE_KERNEL, where a scripted kernel stands behind libc. Suspending
//   vfork calls the child's part there and then resumes the parent, so the
//   child has the parent's memory and runs below vfork's frame, as in Waffle.
//   How the child ends makes no difference there.
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

enum end { EXITS, EXECS, CANNOT_EXEC, KILLED, ENDS };
static const char *const ends[ENDS] = {"_exit", "exec", "a failed exec", "a signal"};
static const char *self;

#ifdef FAKE_KERNEL
#include <assert.h>
#include <wasi/waffle_signal_lock.h>
#include <wasi/waffle_signal_modes.h>

// Each process has a table like the kernel's. The last one runs.
static struct process {
  int modes[_NSIG];
  uint64_t pending;
  int depth;
} processes[4];
static struct process *now = processes;
static int next_pid = 100;
static int resumed;
static void (*childs_part)(void);
extern int32_t __waffle_signal_dispatch(void);

static void deliver(void) {
  while (!now->depth && now->pending) {
    uint64_t before = now->pending;
    now->depth++;
    __waffle_signal_dispatch();
    now->depth = 0;
    if (now->pending == before)
      return;
  }
}

static void send(int sig) {
  if (now->modes[sig] == RP_SIGNAL_HANDLE)
    now->pending |= UINT64_C(1) << sig;
  deliver();
}

int __waffle_runtime_signal(int sig, int mode) {
  if (sig) {
    if (mode == RP_SIGNAL_RAISE)
      return send(sig), 0;
    if (mode == RP_SIGNAL_QUERY)
      return now->modes[sig];
    now->modes[sig] = mode & 0xff;
    return 0;
  }
  if ((mode & 0xff) == RP_SIGNAL_CRITICAL_ENTER) {
    now->depth++;
    return 0;
  }
  assert(now->depth > 0);
  now->depth--;
  if (mode == RP_SIGNAL_CRITICAL_EXIT_DISPATCH)
    deliver();
  return 0;
}
int32_t __waffle_rp_signal(int32_t sig, int32_t mode) {
  return __waffle_runtime_signal(sig, mode);
}
int __waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  (void)how, (void)set;
  if (old)
    *old = 0;
  return 0;
}
int __waffle_runtime_claim_signal(void *info) {
  (void)info;
  int sig = __builtin_ctzll(now->pending);
  now->pending &= now->pending - 1;
  return sig;
}
int32_t __waffle_rp_prlimit(int32_t pid, int32_t resource,
                            const struct rlimit *next, struct rlimit *old) {
  (void)pid, (void)resource, (void)next, (void)old;
  return 0;
}
int32_t __waffle_rp_fork_reserve(void) { return 0; }
int32_t __waffle_rp_fork_resume(void) { return resumed; }
int32_t __wafflify_suspend(int32_t arena, int32_t len) {
  (void)arena, (void)len;
  void (*part)(void) = childs_part;
  now[1] = *now;
  now++;
  now->depth = 0;
  part();
  now--;
  if (now->modes[SIGCHLD] == RP_SIGNAL_HANDLE)
    now->pending |= UINT64_C(1) << SIGCHLD;
  resumed = ++next_pid;
  return 1;
}

static void child(void (*part)(void), enum end end) {
  (void)end, (void)self;
  childs_part = part;
  pid_t pid = vfork();
  assert(pid == next_pid);
}
#else
static void end_as(enum end end) {
  char *const args[] = {(char *)self, "ends", NULL};
  char *const missing[] = {"nothing", NULL};
  if (end == EXECS)
    execv(self, args);
  if (end == CANNOT_EXEC)
    execv("/nothing/here", missing);
  if (end == KILLED)
    kill(getpid(), SIGKILL);
  _exit(end == EXECS);
}

static void child(void (*part)(void), enum end end) {
  pid_t pid = vfork();
  if (pid == 0) {
    part();
    end_as(end);
  }
  int status = -1;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
    ;
  int right = end == KILLED ? WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL
                            : WIFEXITED(status) && WEXITSTATUS(status) == 0;
  if (!right)
    printf("vfork gave %d, and the child ended with %x\n", (int)pid, status);
}
#endif

static volatile sig_atomic_t firsts, seconds, infos, sent_by_me;
static void first(int sig) { (void)sig, firsts++; }
static void second(int sig) { (void)sig, seconds++; }
static void with_info(int sig, siginfo_t *info, void *context) {
  (void)context;
  infos++;
  sent_by_me = info->si_signo == sig;
}
static void set(int sig, void (*handler)(int), int flags) {
  struct sigaction action = {.sa_handler = handler, .sa_flags = flags};
  sigaction(sig, &action, NULL);
}
static void (*handler_of(int sig))(int) {
  struct sigaction action;
  sigaction(sig, NULL, &action);
  return action.sa_handler;
}
static const char *name_of(void (*handler)(int)) {
  if (handler == SIG_DFL)
    return "the default";
  if (handler == SIG_IGN)
    return "ignored";
  if (handler == first)
    return "the first handler";
  return handler == second ? "the second handler" : "something else";
}

// A shell puts the signals of a command back before it starts it.
static void puts_back(void) { set(SIGINT, SIG_DFL, 0); }
static void catches(void) {
  set(SIGINT, second, 0);
  set(SIGUSR2, second, 0);
}
static void resets(void) {
  for (int end = EXITS; end < ENDS; end++) {
    set(SIGINT, first, 0);
    firsts = 0;
    child(puts_back, end);
    raise(SIGINT);
    printf("reset, then %s: %s, ran %d\n", ends[end], name_of(handler_of(SIGINT)), (int)firsts);
  }
}
static void ignored(void) {
  set(SIGINT, SIG_IGN, 0);
  child(catches, EXITS);
  printf("ignored before: %s, never set before: %s\n", name_of(handler_of(SIGINT)),
         name_of(handler_of(SIGUSR2)));
}

static void changes_all(void) {
  struct sigaction action = {.sa_handler = second, .sa_flags = SA_NODEFER};
  sigfillset(&action.sa_mask);
  sigaction(SIGTERM, &action, NULL);
}
static void in_full(void) {
  enum { FLAGS = SA_SIGINFO | SA_RESTART };
  struct sigaction action = {.sa_sigaction = with_info, .sa_flags = FLAGS}, found;
  sigemptyset(&action.sa_mask);
  sigaddset(&action.sa_mask, SIGUSR2);
  sigaddset(&action.sa_mask, SIGRTMIN + 3);
  sigaction(SIGTERM, &action, NULL);
  child(changes_all, EXITS);
  sigaction(SIGTERM, NULL, &found);
  raise(SIGTERM);
  printf("with all it has: handler %d, flags %d, mask %d%d%d, ran %d, with a record %d\n",
         found.sa_sigaction == with_info,
         (found.sa_flags & (FLAGS | SA_NODEFER | SA_RESETHAND)) == FLAGS,
         sigismember(&found.sa_mask, SIGUSR2), sigismember(&found.sa_mask, SIGRTMIN + 3),
         sigismember(&found.sa_mask, SIGUSR1), (int)infos, (int)sent_by_me);
}

static const char *in_middle;
static void has_a_child(void) {
  set(SIGINT, second, 0);
  child(puts_back, EXITS);
  raise(SIGINT);
  in_middle = name_of(handler_of(SIGINT));
}
static void nested(void) {
  set(SIGINT, first, 0);
  firsts = seconds = 0;
  child(has_a_child, EXITS);
  raise(SIGINT);
  printf("a child with a child: %s, ran %d; its parent: %s, ran %d\n", in_middle, (int)seconds,
         name_of(handler_of(SIGINT)), (int)firsts);
}

static void raises(void) {
  raise(SIGINT);
  set(SIGUSR1, second, 0);
  raise(SIGUSR1);
}
static void runs_handlers(void) {
  set(SIGINT, first, SA_RESETHAND);
  set(SIGUSR1, first, 0);
  firsts = seconds = 0;
  child(raises, EXITS);
  printf("handlers ran in the child: %d and %d; ", (int)firsts, (int)seconds);
  raise(SIGINT);
  raise(SIGUSR1);
  printf("after the parent raised both: %d and %d, and it has %s and %s\n", (int)firsts, (int)seconds,
         name_of(handler_of(SIGINT)), name_of(handler_of(SIGUSR1)));
}

static void forgets_children(void) { set(SIGCHLD, SIG_DFL, 0); }
static void hears_of_the_end(void) {
  set(SIGCHLD, first, SA_RESTART);
  for (int end = EXITS; end < ENDS; end++) {
    firsts = 0;
    child(forgets_children, end);
    printf("told of the end by %s: %d\n", ends[end], (int)firsts);
  }
  set(SIGCHLD, SIG_DFL, 0);
}

static rlim_t half;
static void lowers_its_stack(void) {
  struct rlimit limit;
  getrlimit(RLIMIT_STACK, &limit);
  limit.rlim_cur = half;
  setrlimit(RLIMIT_STACK, &limit);
  getrlimit(RLIMIT_STACK, &limit);
  in_middle = limit.rlim_cur == half ? "half" : "another";
}
static void limits(void) {
  struct rlimit before, after;
  getrlimit(RLIMIT_STACK, &before);
  half = before.rlim_cur / 2;
  child(lowers_its_stack, EXITS);
  getrlimit(RLIMIT_STACK, &after);
  printf("stack limit of the child: %s, of its parent: %s\n", in_middle,
         after.rlim_cur == before.rlim_cur && after.rlim_max == before.rlim_max ? "as before"
                                                                                : "changed");
}

#ifdef FAKE_KERNEL
static void ends_in_a_lock(void) { __waffle_lock_enter(); }
static void killed_in_malloc(void) {
  set(SIGINT, first, 0);
  firsts = 0;
  child(ends_in_a_lock, KILLED);
  raise(SIGINT);
  assert(firsts == 1);
}
#endif

int main(int count, char **args) {
  self = args[0];
  if (count > 1 && !strcmp(args[1], "ends"))
    return 0;
  setvbuf(stdout, NULL, _IOLBF, 0);
  resets();
  ignored();
  in_full();
  nested();
  runs_handlers();
  hears_of_the_end();
  limits();
#ifdef FAKE_KERNEL
  killed_in_malloc();
#endif
  return 0;
}
