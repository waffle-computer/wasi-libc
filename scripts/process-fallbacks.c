#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wasi/api.h>

static int polls;
// The poll_oneoff import, which the sleep fallback calls directly.
__wasi_errno_t __wrap___imported_wasi_snapshot_preview1_poll_oneoff(
    const __wasi_subscription_t *in, __wasi_event_t *out, size_t count,
    size_t *nevents) {
  assert(count == 1 && in->u.tag == __WASI_EVENTTYPE_CLOCK);
  assert(in->u.u.clock.timeout == 1000);
  polls++;
  *nevents = 1;
  out->error = 0;
  return 0;
}

#ifdef WITH_PROFILE
static int sleep_result, sleeps, dup_result, plain_dup_result;
int32_t __wrap___waffle_rp_clock_nanosleep(int32_t clock, int flags,
                                           const void *req, void *rem) {
  sleeps++;
  if (sleep_result == -EINTR) {
    struct {
      int64_t sec;
      int32_t nsec, pad;
    } remaining = {0, 500, 0};
    assert(rem);
    memcpy(rem, &remaining, sizeof remaining);
  }
  return sleep_result;
}

int32_t __wrap___waffle_rp_dup(uint32_t fd) { return plain_dup_result; }

int32_t __wrap___waffle_rp_fd_dup(uint32_t fd, uint32_t target,
                                  uint32_t flags) {
  return dup_result;
}

int32_t __wrap___waffle_rp_fd_cloexec(uint32_t fd, int32_t mode) {
  return FD_CLOEXEC;
}

static void duplication(void) {
  dup_result = plain_dup_result = -ENOTSUP;
  assert(fcntl(1, F_DUPFD, 0) == -1 && errno == EINVAL);
  assert(fcntl(1, F_DUPFD_CLOEXEC, 0) == -1 && errno == EINVAL);
  assert(dup(1) == -1 && errno == ENOTSUP);
  assert(dup2(1, 2) == -1 && errno == ENOTSUP);
  assert(dup3(1, 2, O_CLOEXEC) == -1 && errno == ENOTSUP);
  assert(dup2(1, 1) == 1);
  dup_result = -EMFILE;
  assert(fcntl(1, F_DUPFD, 3) == -1 && errno == EMFILE);
  assert(fcntl(1, F_DUPFD_CLOEXEC, 3) == -1 && errno == EMFILE);
  dup_result = 4;
  assert(fcntl(1, F_DUPFD, 3) == 4);
  // What a kernel answers with RLIMIT_NOFILE at 0: the two calls differ.
  dup_result = -EINVAL;
  plain_dup_result = -EMFILE;
  assert(fcntl(1, F_DUPFD, 0) == -1 && errno == EINVAL);
  assert(dup(1) == -1 && errno == EMFILE);
}
#endif

int main(void) {
  struct timespec req = {0, 1000}, rem = {0, 0};
#ifdef WITH_PROFILE
  duplication();
  sleep_result = -ENOSYS;
#endif
  assert(clock_nanosleep(CLOCK_MONOTONIC, 0, &req, &rem) == 0 && polls == 1);
#ifdef WITH_PROFILE
  assert(sleeps == 1);
  sleep_result = -EINTR;
  assert(clock_nanosleep(CLOCK_MONOTONIC, 0, &req, &rem) == EINTR);
  assert(rem.tv_sec == 0 && rem.tv_nsec == 500);
  sleep_result = -EIO;
  assert(clock_nanosleep(CLOCK_MONOTONIC, 0, &req, &rem) == EIO);
  sleep_result = 0;
  assert(clock_nanosleep(CLOCK_MONOTONIC, 0, &req, &rem) == 0);
  assert(sleeps == 4 && polls == 1);
#endif
  return 0;
}
