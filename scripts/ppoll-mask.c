// ppoll and pselect's signal mask with waffle-process.o, against a stand-in
// for runtime_proc.ppoll and Preview 1's poll_oneoff that records each wait.
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <wasi/api.h>

#define SIGNAL_BIT(sig) (UINT64_C(1) << ((sig) - 1))
#define FIRST_RESERVED 32
#define LAST_RESERVED 34
#define FD 3

static int failures;

static void check(const char *what, int condition) {
  if (condition) return;
  printf("FAIL %s (errno %d)\n", what, errno);
  failures++;
}

// The stand-in host. `answer` is the next wait's return value; 0 reports the first
// subscription.
static int plain_waits, masked_waits, pauses;
static int32_t answer;
static uint64_t last_mask;
static uint32_t last_count;
static __wasi_subscription_t last_first;

static void record(const __wasi_subscription_t *in, __wasi_event_t *out, uint32_t count,
                   __wasi_size_t *ready) {
  last_count = count;
  if (count == 0) return;
  last_first = in[0];
  if (answer != 0) return;
  out[0] = (__wasi_event_t){.userdata = in[0].userdata, .type = in[0].u.tag};
  *ready = 1;
}

int32_t __wrap___waffle_rp_ppoll(const __wasi_subscription_t *in, __wasi_event_t *out,
                                 uint32_t count, __wasi_size_t *ready, const uint64_t *mask) {
  masked_waits++;
  check("a masked wait passes a mask", mask != NULL);
  if (mask) last_mask = *mask;
  record(in, out, count, ready);
  return answer;
}

int32_t __wrap___imported_wasi_snapshot_preview1_poll_oneoff(int32_t in, int32_t out,
                                                             int32_t count, int32_t ready) {
  plain_waits++;
  record((const __wasi_subscription_t *)in, (__wasi_event_t *)out, (uint32_t)count,
         (__wasi_size_t *)ready);
  return -answer;
}

int32_t __wrap___waffle_runtime_sigsuspend(const uint64_t *mask, uint32_t mask_len) {
  (void)mask;
  (void)mask_len;
  pauses++;
  return -EINTR;
}

static void reset(int32_t next) {
  plain_waits = masked_waits = pauses = 0;
  last_mask = 0;
  last_count = 0;
  answer = next;
  errno = 0;
}

// SIGUSR1, SIGTERM and, written past sigaddset's check, libc's reserved signals.
static sigset_t mask_with_reserved(void) {
  sigset_t set;
  uint64_t bits = SIGNAL_BIT(SIGUSR1) | SIGNAL_BIT(SIGTERM);
  for (int sig = FIRST_RESERVED; sig <= LAST_RESERVED; sig++) bits |= SIGNAL_BIT(sig);
  memset(&set, 0, sizeof set);
  memcpy(&set, &bits, sizeof bits);
  return set;
}

static const uint64_t application_bits = SIGNAL_BIT(SIGUSR1) | SIGNAL_BIT(SIGTERM);

static void masked_ppoll(void) {
  sigset_t mask = mask_with_reserved();
  struct timespec second = {1, 5};
  struct pollfd entry = {.fd = FD, .events = POLLIN};

  reset(0);
  int got = ppoll(&entry, 1, &second, &mask);
  check("ppoll with a mask waits in runtime_proc.ppoll",
        got == 1 && entry.revents == POLLIN && masked_waits == 1 && plain_waits == 0);
  check("ppoll's mask leaves out signals 32 to 34", last_mask == application_bits);
  check("ppoll keeps its subscriptions and timeout", last_count == 2);
  check("ppoll leaves its timeout alone", second.tv_sec == 1 && second.tv_nsec == 5);

  reset(-EINTR);
  check("an interrupted masked ppoll is EINTR",
        ppoll(&entry, 1, NULL, &mask) == -1 && errno == EINTR && masked_waits == 1);
  reset(-ENOSYS);
  check("a refused masked ppoll keeps its errno",
        ppoll(&entry, 1, NULL, &mask) == -1 && errno == ENOSYS && plain_waits == 0);

  sigset_t empty;
  sigemptyset(&empty);
  reset(0);
  check("an empty mask is a mask", ppoll(&entry, 1, NULL, &empty) == 1 && masked_waits == 1 &&
                                       plain_waits == 0 && last_mask == 0);

  struct timespec invalid = {0, 1000000000};
  reset(0);
  check("a bad timeout fails before the wait",
        ppoll(&entry, 1, &invalid, &mask) == -1 && errno == EINVAL && masked_waits == 0);
}

// Nothing to watch and no timeout: only a signal ends the wait.
static void signals_alone(void) {
  sigset_t mask = mask_with_reserved();
  reset(-EINTR);
  check("a masked ppoll on no fds waits for a signal",
        ppoll(NULL, 0, NULL, &mask) == -1 && errno == EINTR && masked_waits == 1);
  check("it holds one clock that never fires",
        last_count == 1 && last_first.u.tag == __WASI_EVENTTYPE_CLOCK &&
            last_first.u.u.clock.timeout == UINT64_MAX && last_first.u.u.clock.flags == 0);
  reset(-EINTR);
  check("a masked pselect on no fds waits under the mask",
        pselect(0, NULL, NULL, NULL, NULL, &mask) == -1 && errno == EINTR && masked_waits == 1 &&
            pauses == 0 && last_mask == application_bits);
  reset(-EINTR);
  check("an unmasked pselect on no fds still pauses",
        pselect(0, NULL, NULL, NULL, NULL, NULL) == -1 && errno == EINTR && pauses == 1 &&
            masked_waits == 0);
}

static void masked_pselect(void) {
  sigset_t mask = mask_with_reserved();
  struct timespec second = {1, 5};
  fd_set reads;
  FD_ZERO(&reads);
  FD_SET(FD, &reads);
  reset(0);
  int got = pselect(FD + 1, &reads, NULL, NULL, &second, &mask);
  check("pselect with a mask waits in runtime_proc.ppoll",
        got == 1 && FD_ISSET(FD, &reads) && masked_waits == 1 && plain_waits == 0 &&
            last_mask == application_bits);
  check("pselect leaves its timeout alone", second.tv_sec == 1 && second.tv_nsec == 5);
  reset(-EINTR);
  check("an interrupted masked pselect is EINTR and keeps its sets",
        pselect(FD + 1, &reads, NULL, NULL, NULL, &mask) == -1 && errno == EINTR &&
            FD_ISSET(FD, &reads));
}

static void null_mask(void) {
  struct timespec zero = {0, 0};
  struct pollfd entry = {.fd = FD, .events = POLLIN};
  fd_set reads;
  FD_ZERO(&reads);
  FD_SET(FD, &reads);
  reset(0);
  check("ppoll without a mask", ppoll(&entry, 1, &zero, NULL) == 1);
  check("pselect without a mask", pselect(FD + 1, &reads, NULL, NULL, &zero, NULL) == 1);
  check("poll", poll(&entry, 1, 0) == 1);
  check("calls without a mask wait in poll_oneoff", plain_waits == 3 && masked_waits == 0);
}

#ifdef __wasi_pthread_exit__
// Stand-ins for pthread_cancel.o's hooks: acting on a cancel counts instead of exiting.
static int cancel_marker, cancel_pending, cancel_acted;

int __waffle_cancel_mark(int marker) {
  int previous = cancel_marker;
  cancel_marker = marker;
  return previous;
}

int __waffle_cancel_requested(void) { return cancel_marker && cancel_pending; }

int __waffle_cancel_leave(int outer, int error) {
  cancel_marker = outer;
  if (outer || error != EINTR || !cancel_pending) return error;
  cancel_acted++;
  return ECANCELED;
}

void __testcancel(void) {
  if (cancel_pending) cancel_acted++;
}

static void cancellation(void) {
  sigset_t mask = mask_with_reserved();
  struct pollfd entry = {.fd = FD, .events = POLLIN};
  reset(0);
  cancel_pending = 1;
  check("a pending cancel ends a masked ppoll before it waits",
        ppoll(&entry, 1, NULL, &mask) == -1 && errno == ECANCELED && masked_waits == 0 &&
            cancel_acted == 1);
  check("a pending cancel ends a masked pselect before it waits",
        pselect(0, NULL, NULL, NULL, NULL, &mask) == -1 && errno == ECANCELED &&
            masked_waits == 0 && cancel_acted == 2);
  cancel_pending = 0;
  check("the points restore the marker", cancel_marker == 0);
}
#else
static void cancellation(void) {}
#endif

int main(void) {
  masked_ppoll();
  signals_alone();
  masked_pselect();
  null_mask();
  cancellation();
  if (failures) return 1;
  puts("ppoll mask ok");
  return 0;
}
