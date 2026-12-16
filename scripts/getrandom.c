// getrandom(2) and the arc4random family on the host's random source. Prints
// "getrandom ok" when every check passes.
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

// The per-call cap libc documents, from getrandom(2)'s urandom limit.
#define MAX_BYTES ((size_t)33554431)
// A flag bit Linux does not define.
#define UNKNOWN_FLAG 0x0008u
// Enough bytes that all of them being zero means nothing was written.
#define SAMPLE_BYTES 64
// arc4random_uniform's bound in the check.
#define UNIFORM_BOUND 10u
#define UNIFORM_DRAWS 1000

static int failed;

static void check(int ok, const char *what) {
  if (ok)
    return;
  fprintf(stderr, "FAIL: %s (errno %d)\n", what, errno);
  failed = 1;
}

static int any_nonzero(const unsigned char *bytes, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (bytes[i] != 0)
      return 1;
  }
  return 0;
}

static void check_flags(unsigned flags, const char *what) {
  unsigned char bytes[SAMPLE_BYTES] = {0};
  check(getrandom(bytes, sizeof bytes, flags) == (ssize_t)sizeof bytes, what);
  check(any_nonzero(bytes, sizeof bytes), what);
}

static void check_rejected(unsigned flags, const char *what) {
  unsigned char byte = 0;
  errno = 0;
  check(getrandom(&byte, 1, flags) == -1 && errno == EINVAL, what);
}

// An empty request succeeds without passing the buffer to the host, which
// rejects an address past the end of memory; a null buffer fails.
static void check_buffer(void) {
  void *past_memory = (void *)UINTPTR_MAX;
  errno = 0;
  check(getrandom(past_memory, 0, 0) == 0, "an empty request reads no buffer");
  errno = 0;
  check(getrandom(NULL, SAMPLE_BYTES, 0) == -1 && errno == EFAULT,
        "a null buffer fails with EFAULT");
}

static void check_large(void) {
  size_t len = MAX_BYTES + 1;
  unsigned char *bytes = calloc(len, 1);
  check(bytes != NULL, "allocate a request past the cap");
  if (bytes == NULL)
    return;
  check(getrandom(bytes, len, 0) == (ssize_t)MAX_BYTES,
        "a request past the cap returns the cap");
  check(bytes[MAX_BYTES] == 0, "getrandom wrote past the cap");
  check(any_nonzero(bytes + MAX_BYTES - SAMPLE_BYTES, SAMPLE_BYTES),
        "getrandom filled the buffer up to the cap");
  free(bytes);
}

static void check_arc4random(void) {
  unsigned char bytes[SAMPLE_BYTES] = {0};
  arc4random_buf(bytes, sizeof bytes);
  check(any_nonzero(bytes, sizeof bytes), "arc4random_buf");
  for (int i = 0; i < UNIFORM_DRAWS; i++) {
    check(arc4random_uniform(UNIFORM_BOUND) < UNIFORM_BOUND,
          "arc4random_uniform");
  }
  (void)arc4random();
}

int main(void) {
  check_flags(0, "getrandom without flags");
  check_flags(GRND_NONBLOCK, "GRND_NONBLOCK");
  check_flags(GRND_RANDOM, "GRND_RANDOM");
  check_flags(GRND_INSECURE, "GRND_INSECURE");
  check_flags(GRND_NONBLOCK | GRND_RANDOM, "GRND_NONBLOCK | GRND_RANDOM");
  check_flags(GRND_NONBLOCK | GRND_INSECURE, "GRND_NONBLOCK | GRND_INSECURE");
  check(getrandom(NULL, 0, 0) == 0, "an empty request returns 0");
  check_rejected(UNKNOWN_FLAG, "an unknown flag fails with EINVAL");
  check_rejected(GRND_RANDOM | GRND_INSECURE,
                 "GRND_RANDOM | GRND_INSECURE fails with EINVAL");
  check_buffer();
  check_large();
  check_arc4random();
  if (failed)
    return 1;
  puts("getrandom ok");
  return 0;
}
