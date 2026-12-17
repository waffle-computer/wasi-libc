// poll, ppoll, select and pselect with waffle-process.o, against stand-ins for
// runtime_proc.ppoll and Preview 1's poll_oneoff that record each wait.
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <time.h>
#include <wasi/api.h>

#define SIGNAL_BIT(sig) (UINT64_C(1) << ((sig) - 1))
#define FIRST_RESERVED 32
#define LAST_RESERVED 34
#define FD 3
#define NSEC_PER_SEC UINT64_C(1000000000)
// The first whole second whose nanoseconds do not fit in 64 bits.
#define FIRST_OVERFLOWING_SECOND INT64_C(18446744074)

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

#ifdef __wasi_pthread_exit__
// With `cancel_in_wait`, a cancel arrives while the host holds the next wait.
static int cancel_marker, cancel_pending, cancel_acted, cancel_in_wait;

static void cancel_arrives(void) {
  if (!cancel_in_wait) return;
  cancel_in_wait = 0;
  check("the wait runs inside a cancellation point", cancel_marker == 1);
  cancel_pending = 1;
}
#else
static void cancel_arrives(void) {}
#endif

static void record(const __wasi_subscription_t *in, __wasi_event_t *out, uint32_t count,
                   __wasi_size_t *ready) {
  cancel_arrives();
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

static int held_one_clock(uint64_t timeout) {
  return last_count == 1 && last_first.u.tag == __WASI_EVENTTYPE_CLOCK &&
         last_first.u.u.clock.timeout == timeout && last_first.u.u.clock.flags == 0;
}

// Nothing to watch and no timeout: only a signal ends the wait.
static void signals_alone(void) {
  sigset_t mask = mask_with_reserved();
  struct pollfd negative[] = {{.fd = -1, .events = POLLIN, .revents = POLLIN},
                              {.fd = -FD, .events = 0, .revents = POLLIN}};
  reset(-EINTR);
  check("a masked ppoll on no fds waits for a signal",
        ppoll(NULL, 0, NULL, &mask) == -1 && errno == EINTR && masked_waits == 1);
  check("it holds one clock that never fires", held_one_clock(UINT64_MAX));
  reset(-EINTR);
  check("an unmasked ppoll on no fds waits for a signal",
        ppoll(NULL, 0, NULL, NULL) == -1 && errno == EINTR && plain_waits == 1 &&
            masked_waits == 0 && held_one_clock(UINT64_MAX));
  reset(-EINTR);
  check("poll on no fds waits for a signal",
        poll(NULL, 0, -1) == -1 && errno == EINTR && plain_waits == 1 &&
            held_one_clock(UINT64_MAX));
  reset(-EINTR);
  check("poll on negative fds alone waits for a signal",
        poll(negative, 2, -1) == -1 && errno == EINTR && plain_waits == 1 &&
            held_one_clock(UINT64_MAX));
  check("poll clears a negative fd's revents",
        negative[0].revents == 0 && negative[1].revents == 0);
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

// A timeout past 64-bit nanoseconds waits for as long as a clock can.
static void long_timeouts(void) {
  sigset_t mask = mask_with_reserved();
  struct timespec fits = {FIRST_OVERFLOWING_SECOND - 1, 709551614};
  struct timespec seconds_overflow = {FIRST_OVERFLOWING_SECOND, 0};
  struct timespec sum_overflows = {FIRST_OVERFLOWING_SECOND - 1, 709551616};
  struct timeval longest_select = {INT64_MAX, 999999};
  reset(-EINTR);
  ppoll(NULL, 0, &fits, NULL);
  check("a timeout just below the clamp is exact", held_one_clock(UINT64_MAX - 1));
  reset(-EINTR);
  ppoll(NULL, 0, &seconds_overflow, NULL);
  check("ppoll clamps seconds that overflow", plain_waits == 1 && held_one_clock(UINT64_MAX));
  reset(-EINTR);
  ppoll(NULL, 0, &sum_overflows, NULL);
  check("ppoll clamps nanoseconds that overflow",
        plain_waits == 1 && held_one_clock(UINT64_MAX));
  reset(-EINTR);
  ppoll(NULL, 0, &seconds_overflow, &mask);
  check("a masked ppoll clamps its timeout", masked_waits == 1 && held_one_clock(UINT64_MAX));
  reset(-EINTR);
  pselect(0, NULL, NULL, NULL, &seconds_overflow, &mask);
  check("pselect clamps its timeout", masked_waits == 1 && held_one_clock(UINT64_MAX));
  reset(-EINTR);
  select(0, NULL, NULL, NULL, &longest_select);
  check("select clamps its timeout", plain_waits == 1 && held_one_clock(UINT64_MAX));
  reset(-EINTR);
  poll(NULL, 0, INT32_MAX);
  check("poll's longest timeout is exact",
        plain_waits == 1 && held_one_clock(INT32_MAX * UINT64_C(1000000)));
}

// select carries whole seconds in tv_usec into tv_sec instead of refusing them.
static void select_microseconds(void) {
  struct timeval second = {0, 1000000};
  struct timeval carried = {1, 2500001};
  struct timeval overflows = {INT64_MAX, 1000000};
  struct timeval invalid[] = {{0, -1}, {-1, 0}, {-1, 1000000}};
  reset(-EINTR);
  select(0, NULL, NULL, NULL, &second);
  check("select takes a second of microseconds", plain_waits == 1 && held_one_clock(NSEC_PER_SEC));
  reset(-EINTR);
  select(0, NULL, NULL, NULL, &carried);
  check("select adds its seconds and microseconds",
        plain_waits == 1 && held_one_clock(UINT64_C(3500001000)));
  check("select leaves its timeout alone", carried.tv_sec == 1 && carried.tv_usec == 2500001);
  reset(-EINTR);
  select(0, NULL, NULL, NULL, &overflows);
  check("select clamps seconds that overflow", plain_waits == 1 && held_one_clock(UINT64_MAX));
  for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
    reset(0);
    check("select refuses a negative timeout",
          select(0, NULL, NULL, NULL, &invalid[i]) == -1 && errno == EINVAL && plain_waits == 0);
  }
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
  check("a pending cancel ends a poll on no fds before it waits",
        poll(NULL, 0, -1) == -1 && errno == ECANCELED && plain_waits == 0 && cancel_acted == 3);
  cancel_pending = 0;
  check("the points restore the marker", cancel_marker == 0);
}

// A cancel that arrives while the host holds the wait acts only if it interrupted the wait.
static void cancel_during_wait(void) {
  sigset_t mask = mask_with_reserved();
  struct pollfd entry = {.fd = FD, .events = POLLIN};
  cancel_acted = 0;

  reset(-EINTR);
  cancel_in_wait = 1;
  check("a cancel that interrupts a masked ppoll acts",
        ppoll(&entry, 1, NULL, &mask) == -1 && errno == ECANCELED && masked_waits == 1 &&
            cancel_acted == 1);
  cancel_pending = 0;

  reset(-EINTR);
  cancel_in_wait = 1;
  check("a cancel that interrupts a poll on no fds acts",
        poll(NULL, 0, -1) == -1 && errno == ECANCELED && plain_waits == 1 && cancel_acted == 2);
  cancel_pending = 0;

  reset(0);
  cancel_in_wait = 1;
  check("a committed masked ppoll returns its result",
        ppoll(&entry, 1, NULL, &mask) == 1 && entry.revents == POLLIN && masked_waits == 1 &&
            cancel_acted == 2);
  check("the cancel stays pending for the next point",
        cancel_pending == 1 && ppoll(&entry, 1, NULL, &mask) == -1 && errno == ECANCELED &&
            masked_waits == 1 && cancel_acted == 3);
  cancel_pending = 0;

  entry.revents = 0;
  reset(0);
  cancel_in_wait = 1;
  check("a committed poll returns its result",
        poll(&entry, 1, -1) == 1 && entry.revents == POLLIN && plain_waits == 1 &&
            cancel_pending == 1 && cancel_acted == 3);
  cancel_pending = 0;

  fd_set reads;
  FD_ZERO(&reads);
  FD_SET(FD, &reads);
  reset(-EINTR);
  cancel_in_wait = 1;
  check("a cancel that interrupts a masked pselect acts",
        pselect(FD + 1, &reads, NULL, NULL, NULL, &mask) == -1 && errno == ECANCELED &&
            masked_waits == 1 && cancel_acted == 4);
  cancel_pending = 0;
  reset(0);
  cancel_in_wait = 1;
  check("a committed masked pselect returns its result",
        pselect(FD + 1, &reads, NULL, NULL, NULL, &mask) == 1 && FD_ISSET(FD, &reads) &&
            masked_waits == 1 && cancel_pending == 1 && cancel_acted == 4);
  cancel_pending = 0;
  check("every point restores the marker", cancel_marker == 0);
}
#else
static void cancellation(void) {}
static void cancel_during_wait(void) {}
#endif

int main(void) {
  masked_ppoll();
  signals_alone();
  masked_pselect();
  long_timeouts();
  select_microseconds();
  null_mask();
  cancellation();
  cancel_during_wait();
  if (failures) return 1;
  puts("ppoll mask ok");
  return 0;
}
