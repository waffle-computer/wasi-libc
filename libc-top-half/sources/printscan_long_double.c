// The default printf and scanf are built without long double conversions
// (printscan.h). A program that uses one without -lc-printscan-long-double
// reaches this, from inside the conversion, with the stream's lock held.
#if defined(__wasip1__)
#include <stdlib.h>
#include <unistd.h>
#include <wasi/api.h>

// The library that adds long double conversions to printf and scanf.
#define LONG_DOUBLE_LIBRARY "-lc-printscan-long-double"
#define LONG_DOUBLE_MESSAGE                                                    \
  "long double conversions (%L) need " LONG_DOUBLE_LIBRARY " in the link\n"

// Writes the message to stderr through the Preview 1 import, not through
// stdio, which could re-enter the stream that is failing, nor through write(),
// a name a strict ISO C program may define for itself. errno is left alone.
// Neither the write nor abort() takes a stdio lock, so holding the caller's
// does not matter. In a Waffle link, abort() (waffle-abort.c) first raises
// SIGABRT through RP_SIGNAL_RAISE, so an installed handler runs, and only then
// ends the process through RP_SIGNAL_ABORT. A stock WASI link traps.
__attribute__((__cold__, __noreturn__)) void
__wasilibc_long_double_not_supported(void) {
  static const char message[] = LONG_DOUBLE_MESSAGE;
  __wasi_ciovec_t iov = {(const uint8_t *)message, sizeof message - 1};
  __wasi_size_t written;
  (void)__wasi_fd_write(STDERR_FILENO, &iov, 1, &written);
  abort();
}
#endif
