// Without waffle-process.o the host delivers no signals, so ppoll and pselect accept a mask and
// wait in poll_oneoff. Nothing could end a wait on no descriptors without a timeout, so that fails.
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/select.h>

int main(void) {
  struct timespec zero = {0, 0};
  sigset_t mask;
  sigfillset(&mask);
  if (ppoll(NULL, 0, &zero, NULL) != 0 || ppoll(NULL, 0, &zero, &mask) != 0) return 1;
  if (pselect(0, NULL, NULL, NULL, &zero, NULL) != 0) return 2;
  if (pselect(0, NULL, NULL, NULL, &zero, &mask) != 0) return 3;
  if (poll(NULL, 0, -1) != -1 || errno != ENOTSUP) return 4;
  errno = 0;
  if (ppoll(NULL, 0, NULL, &mask) != -1 || errno != ENOTSUP) return 5;
  struct pollfd negative = {.fd = -1, .events = POLLIN};
  errno = 0;
  if (poll(&negative, 1, -1) != -1 || errno != ENOTSUP) return 6;
  // The host accepts the clamped timeout.
  struct timespec longest = {INT64_MAX, 999999999};
  struct pollfd output = {.fd = 1, .events = POLLOUT};
  if (ppoll(&output, 1, &longest, NULL) != 1 || output.revents != POLLOUT) return 7;
  puts("ppoll mask stock ok");
  return 0;
}
