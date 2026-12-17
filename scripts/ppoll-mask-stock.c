// Without waffle-process.o the host delivers no signals, so ppoll and pselect accept a mask and
// wait in poll_oneoff.
#define _GNU_SOURCE
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/select.h>

int main(void) {
  struct timespec zero = {0, 0};
  sigset_t mask;
  sigfillset(&mask);
  if (ppoll(NULL, 0, &zero, NULL) != 0 || ppoll(NULL, 0, &zero, &mask) != 0) return 1;
  if (pselect(0, NULL, NULL, NULL, &zero, NULL) != 0) return 2;
  if (pselect(0, NULL, NULL, NULL, &zero, &mask) != 0) return 3;
  puts("ppoll mask stock ok");
  return 0;
}
