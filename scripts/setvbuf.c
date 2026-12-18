// What stderr writes, and when, after each setvbuf mode, for setvbuf.sh. One case per run, because
// setvbuf's effect depends on what happened to the stream before. Every expectation is native
// glibc's; built natively (cc setvbuf.c), the same checks run against Linux.
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>

#define CHECK(condition) check(condition, #condition, __LINE__)

enum { LONG_OUTPUT = 5000, MAX_LOG = 4096, LARGE_SIZE = 65536, FEW_WRITES = 10 };

static const char *current;

static void check(int ok, const char *condition, int line) {
  if (ok) return;
  printf("%s: line %d: %s\n", current, line, condition);
  exit(1);
}

// Every write to descriptor 2 since the last look, as "[bytes][bytes]", and how many there were.
static char log_text[MAX_LOG];
static size_t log_length;
static int log_count;

static void record(const void *bytes, size_t length) {
  log_count++;
  if (log_length + length + 3 > sizeof log_text) return;
  log_text[log_length++] = '[';
  memcpy(log_text + log_length, bytes, length);
  log_length += length;
  log_text[log_length++] = ']';
  log_text[log_length] = 0;
}

#ifdef __wasm__
static int capturing;
ssize_t __real___writev_nocancel(int, const struct iovec *, int);
ssize_t __wrap___writev_nocancel(int fd, const struct iovec *iov, int count) {
  if (fd != STDERR_FILENO || !capturing) return __real___writev_nocancel(fd, iov, count);
  char bytes[LONG_OUTPUT];
  size_t length = 0;
  for (int i = 0; i < count; i++) {
    memcpy(bytes + length, iov[i].iov_base, iov[i].iov_len);
    length += iov[i].iov_len;
  }
  record(bytes, length);
  return length;
}
static void capture(void) { capturing = 1; }
static void drain(void) {}
static void release(void) { capturing = 0; }
#else
// Each write to a sequenced-packet socket arrives as one message.
#include <sys/socket.h>
static int reader;
static void capture(void) {
  int ends[2];
  CHECK(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, ends));
  CHECK(dup2(ends[1], STDERR_FILENO) == STDERR_FILENO);
  reader = ends[0];
}
static void drain(void) {
  char bytes[LONG_OUTPUT];
  ssize_t length;
  while ((length = recv(reader, bytes, sizeof bytes, MSG_DONTWAIT)) > 0) record(bytes, length);
}
static void release(void) {} // freopen already replaced the socket
#endif

static void forget(void) {
  log_text[0] = 0;
  log_length = log_count = 0;
}

static int wrote(const char *expected) {
  drain();
  int same = !strcmp(log_text, expected);
  if (!same) printf("%s: wrote %s\n", current, log_text);
  forget();
  return same;
}

static int put_many(int count) {
  for (int i = 0; i < count; i++) {
    putc('x', stderr);
    drain();
  }
  fflush(stderr);
  drain();
  int writes = log_count;
  forget();
  return writes;
}

static void expect_unbuffered(void) {
  putc('a', stderr);
  putc('b', stderr);
  CHECK(wrote("[a][b]"));
  fputs("cd", stderr);
  fputs("ef", stderr);
  CHECK(wrote("[cd][ef]"));
  fprintf(stderr, "%d-%s", 12, "gh");
  fprintf(stderr, "i%d", 3);
  CHECK(wrote("[12-gh][i3]"));
  fflush(stderr);
  CHECK(wrote(""));
}

static void write_text(void) {
  putc('a', stderr);
  fputs("bc", stderr);
  fprintf(stderr, "%d-%s", 12, "gh");
}

static void expect_line_buffered(void) {
  write_text();
  CHECK(wrote(""));
  fflush(stderr);
  CHECK(wrote("[abc12-gh]"));
  write_text();
  putc('\n', stderr);
  CHECK(wrote("[abc12-gh\n]"));
  fputs("d\n", stderr);
  fprintf(stderr, "e%d\n", 1);
  CHECK(wrote("[d\n][e1\n]"));
  CHECK(put_many(LONG_OUTPUT) < FEW_WRITES);
}

static void expect_fully_buffered(void) {
  write_text();
  putc('\n', stderr);
  fputs("d\n", stderr);
  fprintf(stderr, "e%d\n", 1);
  CHECK(wrote(""));
  fflush(stderr);
  CHECK(wrote("[abc12-gh\nd\ne1\n]"));
  CHECK(put_many(LONG_OUTPUT) < FEW_WRITES);
}

// glibc keeps a one-byte buffer here and so holds the last byte back until the next write, where
// this libc writes it at once. Neither joins bytes: every putc costs a write.
static void expect_no_buffer(void) {
  CHECK(put_many(LONG_OUTPUT) >= LONG_OUTPUT - 1);
}

static void set(int mode, size_t size) { CHECK(!setvbuf(stderr, NULL, mode, size)); }

static void set_default(void) { expect_unbuffered(); }

static void set_none(void) {
  set(_IONBF, 0);
  expect_unbuffered();
}

static void set_line(void) {
  set(_IOLBF, BUFSIZ);
  expect_line_buffered();
}

static void set_line_zero(void) {
  set(_IOLBF, 0);
  expect_line_buffered();
}

static void set_line_one(void) {
  set(_IOLBF, 1);
  expect_line_buffered();
}

static void set_line_large(void) {
  set(_IOLBF, LARGE_SIZE);
  expect_line_buffered();
}

static void set_linebuf(void) {
  setlinebuf(stderr);
  expect_line_buffered();
}

static void set_full(void) {
  set(_IOFBF, 0);
  expect_fully_buffered();
}

static void set_line_then_full(void) {
  set(_IOLBF, 0);
  set(_IOFBF, 0);
  expect_fully_buffered();
}

static void set_full_then_line(void) {
  set(_IOFBF, 0);
  set(_IOLBF, 0);
  expect_line_buffered();
}

static void set_line_then_none(void) {
  set(_IOLBF, 0);
  set(_IONBF, 0);
  expect_unbuffered();
}

static void set_none_then_line(void) {
  set(_IONBF, 0);
  set(_IOLBF, BUFSIZ);
  expect_no_buffer();
}

static void set_none_then_full(void) {
  set(_IONBF, 0);
  set(_IOFBF, BUFSIZ);
  expect_no_buffer();
}

static void set_line_none_line(void) {
  set(_IOLBF, 0);
  set(_IONBF, 0);
  set(_IOLBF, 0);
  expect_no_buffer();
}

static void set_after_output(void) {
  putc('w', stderr);
  CHECK(wrote("[w]"));
  set(_IOLBF, BUFSIZ);
  expect_no_buffer();
}

static void set_own(void) {
  static char own[64];
  CHECK(!setvbuf(stderr, own, _IOLBF, sizeof own));
  set(_IOLBF, 0);
  CHECK(put_many(LONG_OUTPUT) > LONG_OUTPUT / (int)sizeof own);
}

static void set_unknown(void) {
  CHECK(setvbuf(stderr, NULL, 7, 0));
  expect_unbuffered();
}

static void print_error(void) {
  set(_IOLBF, 0);
  perror("a");
  drain();
  CHECK(log_count == 1);
}

static void close_stream(void) {
  set(_IOLBF, 0);
  fputs("tail", stderr);
  CHECK(wrote(""));
  CHECK(!fclose(stderr));
  CHECK(wrote("[tail]"));
}

// The old stream's bytes go to the old file. A reopened stream can get a buffer again.
static void reopen_stream(void) {
  set(_IOLBF, 0);
  fputs("tail", stderr);
  set(_IONBF, 0);
  fflush(stderr);
  CHECK(wrote("[tail]"));
  CHECK(freopen("reopened", "w+", stderr) == stderr);
  release();
  set(_IOLBF, 0);
  fputs("kept", stderr);
  char seen[16] = "";
  CHECK(pread(fileno(stderr), seen, sizeof seen, 0) == 0);
  CHECK(!fflush(stderr));
  CHECK(pread(fileno(stderr), seen, sizeof seen, 0) == 4 && !strcmp(seen, "kept"));
}

// These two write to the real stderr, where setvbuf.sh looks.
static void leave_by_exit(void) {
  set(_IOLBF, 0);
  fputs("tail", stderr);
}

static void leave_at_once(void) {
  set(_IOLBF, 0);
  fputs("tail", stderr);
  puts("leave-at-once ok");
  fflush(stdout);
  _exit(0);
}

static const struct {
  const char *name;
  void (*run)(void);
  int real_stderr;
} cases[] = {
    {"default", set_default},
    {"none", set_none},
    {"line", set_line},
    {"line-zero", set_line_zero},
    {"line-one", set_line_one},
    {"line-large", set_line_large},
    {"setlinebuf", set_linebuf},
    {"full", set_full},
    {"line-then-full", set_line_then_full},
    {"full-then-line", set_full_then_line},
    {"line-then-none", set_line_then_none},
    {"none-then-line", set_none_then_line},
    {"none-then-full", set_none_then_full},
    {"line-none-line", set_line_none_line},
    {"after-output", set_after_output},
    {"own", set_own},
    {"unknown", set_unknown},
    {"perror", print_error},
    {"fclose", close_stream},
    {"freopen", reopen_stream},
    {"exit", leave_by_exit, 1},
    {"leave-at-once", leave_at_once, 1},
};
enum { CASES = sizeof cases / sizeof *cases };

// Without an argument, lists the cases.
int main(int argc, char **argv) {
  for (int i = 0; i < CASES; i++) {
    if (argc < 2) {
      puts(cases[i].name);
      continue;
    }
    if (strcmp(argv[1], cases[i].name)) continue;
    current = cases[i].name;
    if (!cases[i].real_stderr) capture();
    cases[i].run();
    printf("%s ok\n", current);
    return 0;
  }
  return argc > 1;
}
