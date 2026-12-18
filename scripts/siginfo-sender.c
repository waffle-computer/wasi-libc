// Who sent a signal, as a handler and sigwaitinfo report it. The hooks stand in for the kernel
// and write the record it writes for kill, sigqueue, pthread_kill, a child and a timer.
#define _GNU_SOURCE
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wasi/waffle_siginfo.h>

#define SENDER 55
#define SENDER_UID 1000
#define VALUE 999
#define EXIT_STATUS 7
#define TIMER 9
#define OVERRUN 3

int32_t __waffle_signal_dispatch(void);

static const struct sent {
  const char *what;
  struct waffle_raw_siginfo raw;
} sent[] = {
    {"kill", {.code = SI_USER, .pid = SENDER, .val_hi = SENDER_UID}},
    {"sigqueue", {.code = SI_QUEUE, .pid = SENDER, .val_lo = VALUE, .val_hi = SENDER_UID}},
    {"pthread_kill", {.code = SI_TKILL, .pid = SENDER, .val_hi = SENDER_UID}},
    {"child",
     {.code = CLD_EXITED, .pid = SENDER, .status = EXIT_STATUS, .val_hi = SENDER_UID}},
    {"timer", {.code = SI_TIMER, .pid = TIMER, .val_lo = VALUE, .overrun = OVERRUN}},
};

static const struct sent *now;
static int unclaimed, handled, failures;

static void expect(int condition, const char *where, const char *what) {
  if (condition) return;
  printf("FAIL: %s in %s: %s\n", now->what, where, what);
  failures++;
}

// A kernel may leave part of the record alone, so libc hands it over cleared.
static void write_record(struct waffle_raw_siginfo *raw, const char *where) {
  static const struct waffle_raw_siginfo cleared;
  expect(!memcmp(raw, &cleared, sizeof cleared), where, "the record was not cleared");
  *raw = now->raw;
}

int __wrap___waffle_runtime_claim_signal(struct waffle_raw_siginfo *raw) {
  if (!unclaimed) return 0;
  unclaimed = 0;
  write_record(raw, "a handler");
  return SIGUSR1;
}

int __wrap___waffle_runtime_signal(int signal, int mode) {
  (void)signal, (void)mode;
  return 0;
}

int __wrap___waffle_runtime_signal_mask(int how, const uint64_t *set, uint64_t *old) {
  (void)how, (void)set;
  if (old) *old = 0;
  return 0;
}

int32_t __wrap___waffle_runtime_sigtimedwait(const uint64_t *set, int32_t *signo,
                                             struct waffle_raw_siginfo *raw,
                                             const void *timeout) {
  (void)set, (void)timeout;
  write_record(raw, "sigwaitinfo");
  *signo = SIGUSR1;
  return 0;
}

static void check(const siginfo_t *info, const char *where) {
  int code = now->raw.code;
  expect(info->si_signo == SIGUSR1 && info->si_code == code, where, "signal or code");
  if (code == SI_TIMER) {
    expect(info->si_timerid == TIMER && info->si_overrun == OVERRUN, where, "timer");
    expect(info->si_value.sival_int == VALUE, where, "value");
    return;
  }
  expect(info->si_pid == SENDER, where, "pid");
  expect(info->si_uid == SENDER_UID, where, "uid");
  if (code == SI_QUEUE) expect(info->si_value.sival_int == VALUE, where, "value");
  if (code == CLD_EXITED) expect(info->si_status == EXIT_STATUS, where, "status");
}

static void on_signal(int signal, siginfo_t *info, void *context) {
  (void)signal, (void)context;
  handled++;
  check(info, "a handler");
}

int main(void) {
  struct sigaction action = {.sa_sigaction = on_signal, .sa_flags = SA_SIGINFO};
  sigset_t set;
  if (sigaction(SIGUSR1, &action, NULL) || sigemptyset(&set) || sigaddset(&set, SIGUSR1))
    return 1;
  for (size_t i = 0; i < sizeof sent / sizeof *sent; i++) {
    now = &sent[i];
    unclaimed = 1;
    handled = 0;
    __waffle_signal_dispatch();
    expect(handled == 1, "a handler", "it did not run once");
    siginfo_t info;
    expect(sigwaitinfo(&set, &info) == SIGUSR1, "sigwaitinfo", "result");
    check(&info, "sigwaitinfo");
  }
  if (failures) return 1;
  puts("siginfo sender ok");
  return 0;
}
