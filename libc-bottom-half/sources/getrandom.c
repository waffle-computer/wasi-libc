#include <errno.h>
#include <stddef.h>
#include <sys/random.h>
#include <wasi/api.h>
#include <wasi/libc.h>

// Every flag Linux accepts. The host's random source never blocks and has one
// pool, so all three read the same bytes.
#define GETRANDOM_KNOWN_FLAGS (GRND_NONBLOCK | GRND_RANDOM | GRND_INSECURE)

// Linux rejects asking for the blocking pool and for possibly uninitialized
// bytes at once.
#define GETRANDOM_CONFLICTING_FLAGS (GRND_RANDOM | GRND_INSECURE)

// The most bytes one call returns. getrandom(2) documents this cap for the
// urandom source (INT_MAX >> 6); a longer request returns this many and the
// caller asks again, as it must on Linux.
#define GETRANDOM_MAX_BYTES ((size_t)33554431)

ssize_t getrandom(void *buffer, size_t len, unsigned flags) {
  if ((flags & ~GETRANDOM_KNOWN_FLAGS) != 0 ||
      (flags & GETRANDOM_CONFLICTING_FLAGS) == GETRANDOM_CONFLICTING_FLAGS) {
    errno = EINVAL;
    return -1;
  }
  // As on Linux: an empty request succeeds without touching the buffer, and a
  // null one fails. Address 0 is ordinary linear memory, so the host would
  // otherwise fill it.
  if (len == 0) {
    return 0;
  }
  if (buffer == NULL) {
    errno = EFAULT;
    return -1;
  }
  if (len > GETRANDOM_MAX_BYTES) {
    len = GETRANDOM_MAX_BYTES;
  }

#if defined(__wasip1__)
  int r = __wasi_random_get(buffer, len);
#elif defined(__wasip2__) || defined(__wasip3__) || defined(__webp2__)
  int r = __wasilibc_random(buffer, len);
#else
#error "Unsupported WASI version"
#endif
  if (r != 0) {
    errno = r;
    return -1;
  }
  return (ssize_t)len;
}
