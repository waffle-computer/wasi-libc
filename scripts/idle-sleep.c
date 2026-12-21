// Cooperative idle sleep hooks (waffle-idle-sleep.o) against wrapped
// runtime_proc.sleep_* and wafflify.suspend stand-ins.
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#ifdef WITH_FORK_LONGJMP
#include <setjmp.h>
#endif
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/uio.h>
#include <unistd.h>
#include <wasi/api.h>

#define SLEEP_YIELD_RC (-2048)
#define WAFFLIFY_RESUMED 1
#define EXPECTED_ARENA_BYTES (64u * 1024u)
#define TEST_FD 7
#define SENTINEL_ERRNO EEXIST
#define MAX_SCRIPT 8

static int failures;

static void check(const char *what, int condition) {
  if (condition) return;
  printf("FAIL %s (errno %d)\n", what, errno);
  failures++;
}

static int32_t read_script[MAX_SCRIPT];
static size_t read_script_len;
static size_t read_script_pos;
static const char *read_payload;
static size_t last_read_iovcnt;
static size_t last_read_iov_len[2];

static int32_t poll_script[MAX_SCRIPT];
static size_t poll_script_len;
static size_t poll_script_pos;
static int last_poll_had_mask;
static uint64_t last_poll_mask;

static int32_t reserve_script[MAX_SCRIPT];
static size_t reserve_script_len;
static size_t reserve_script_pos;

static int32_t suspend_return = WAFFLIFY_RESUMED;
static uintptr_t last_reserve_arena;
static size_t last_reserve_len;
static uintptr_t last_suspend_arena;
static int32_t last_suspend_len;
static char trace[32];
static size_t trace_len;

static void trace_push(char ch) {
  if (trace_len + 1 < sizeof(trace)) {
    trace[trace_len++] = ch;
    trace[trace_len] = '\0';
  }
}

static void reset_scripts(void) {
  read_script_len = read_script_pos = 0;
  read_payload = NULL;
  last_read_iovcnt = 0;
  last_read_iov_len[0] = last_read_iov_len[1] = 0;
  poll_script_len = poll_script_pos = 0;
  last_poll_had_mask = 0;
  last_poll_mask = 0;
  reserve_script_len = reserve_script_pos = 0;
  suspend_return = WAFFLIFY_RESUMED;
  last_reserve_arena = last_suspend_arena = 0;
  last_reserve_len = 0;
  last_suspend_len = 0;
  trace_len = 0;
  trace[0] = '\0';
}

#ifdef WITH_FORK_LONGJMP
static sigjmp_buf fork_land_env;
static int fork_longjmp_armed;
static int fork_longjmp_calls;

_Noreturn void __waffle_fork_longjmp(void) {
  fork_longjmp_calls++;
  if (!fork_longjmp_armed) __builtin_trap();
  fork_longjmp_armed = 0;
  siglongjmp(fork_land_env, 1);
}
#endif

#ifdef __wasi_pthread_exit__
static int cancel_pending;
static int cancel_acted;

int __waffle_cancel_mark(int marker) {
  (void)marker;
  return 0;
}

int __waffle_cancel_requested(void) { return cancel_pending; }

int __waffle_cancel_leave(int outer, int error) {
  (void)outer;
  if (error == EINTR && cancel_pending) {
    cancel_pending = 0;
    cancel_acted = 1;
    return ECANCELED;
  }
  return error;
}
#endif

static size_t copy_payload_to_iovs(const __wasi_iovec_t *iovs, size_t iovcnt,
                                   const char *src) {
  size_t remaining = strlen(src);
  size_t copied = 0;
  for (size_t i = 0; i < iovcnt && remaining > 0; i++) {
    size_t chunk = iovs[i].buf_len < remaining ? iovs[i].buf_len : remaining;
    if (chunk > 0) {
      memcpy(iovs[i].buf, src + copied, chunk);
      copied += chunk;
      remaining -= chunk;
    }
  }
  return copied;
}

int32_t __wrap___waffle_rp_sleep_read(int32_t fd, const __wasi_iovec_t *iovs,
                                      size_t iovcnt, size_t *nread) {
  (void)fd;
  trace_push('r');
  last_read_iovcnt = iovcnt;
  last_read_iov_len[0] = iovcnt > 0 ? iovs[0].buf_len : 0;
  last_read_iov_len[1] = iovcnt > 1 ? iovs[1].buf_len : 0;
  if (read_script_pos >= read_script_len) return -EIO;
  int32_t rc = read_script[read_script_pos++];
  if (rc == 0) {
    *nread = read_payload ? copy_payload_to_iovs(iovs, iovcnt, read_payload) : 0;
  }
  return rc;
}

int32_t __wrap___waffle_rp_sleep_ppoll(const __wasi_subscription_t *in,
                                       __wasi_event_t *out,
                                       size_t nsubscriptions, size_t *nevents,
                                       const uint64_t *sigmask) {
  trace_push('p');
  last_poll_had_mask = sigmask != NULL;
  last_poll_mask = sigmask ? *sigmask : 0;
  if (poll_script_pos >= poll_script_len) return -EIO;
  int32_t rc = poll_script[poll_script_pos++];
  if (rc == 0 && nsubscriptions > 0) {
    out[0] = (__wasi_event_t){.userdata = in[0].userdata, .type = in[0].u.tag};
    *nevents = 1;
  }
  return rc;
}

int32_t __wrap___waffle_rp_sleep_reserve(void *arena, size_t len) {
  trace_push('R');
  last_reserve_arena = (uintptr_t)arena;
  last_reserve_len = len;
  if (reserve_script_pos >= reserve_script_len) return 0;
  return reserve_script[reserve_script_pos++];
}

int32_t __wrap___wafflify_suspend(int32_t arena, int32_t len) {
  trace_push('S');
  last_suspend_arena = (uintptr_t)(uint32_t)arena;
  last_suspend_len = len;
  return suspend_return;
}

int32_t __wrap___waffle_rp_sleep_resume(void) {
  trace_push('M');
  return 0;
}

static void test_sleep_read_paths(void) {
  char buf[16];

  // 1. Success (rc == 0) preserving pre-existing errno.
  reset_scripts();
  read_script[0] = 0;
  read_script_len = 1;
  read_payload = "hello";
  errno = SENTINEL_ERRNO;
  ssize_t got = read(TEST_FD, buf, sizeof(buf));
  check("read success count", got == 5);
  check("read success data", memcmp(buf, "hello", 5) == 0);
  check("read success keeps errno", errno == SENTINEL_ERRNO);

  // 2. -EBADF and -EINTR normalization.
  reset_scripts();
  read_script[0] = -EBADF;
  read_script_len = 1;
  errno = 0;
  check("read -EBADF", read(TEST_FD, buf, sizeof(buf)) == -1 && errno == EBADF);

  reset_scripts();
  read_script[0] = -EINTR;
  read_script_len = 1;
  errno = 0;
  check("read -EINTR", read(TEST_FD, buf, sizeof(buf)) == -1 && errno == EINTR);

  // 3. ENOTCAPABLE maps to EBADF in read(), stays ENOTCAPABLE in readv().
  reset_scripts();
  read_script[0] = -__WASI_ERRNO_NOTCAPABLE;
  read_script_len = 1;
  errno = 0;
  check("read -ENOTCAPABLE -> EBADF",
        read(TEST_FD, buf, sizeof(buf)) == -1 && errno == EBADF);

  struct iovec iov[2] = {{buf, 2}, {buf + 2, 4}};
  reset_scripts();
  read_script[0] = -__WASI_ERRNO_NOTCAPABLE;
  read_script_len = 1;
  errno = 0;
  check("readv -ENOTCAPABLE preserved",
        readv(TEST_FD, iov, 2) == -1 && errno == __WASI_ERRNO_NOTCAPABLE);

  // 4. Unexpected positive rc on sleep_read fails with EINVAL, never fork_longjmp.
  reset_scripts();
  read_script[0] = 1;
  read_script_len = 1;
  errno = 0;
  check("read positive rc -> EINVAL",
        read(TEST_FD, buf, sizeof(buf)) == -1 && errno == EINVAL);
#ifdef WITH_FORK_LONGJMP
  check("read positive rc never invokes fork_longjmp", fork_longjmp_calls == 0);
#endif

  // 5. Yield -> reserve refusal (-EAGAIN) -> retry -> yield -> reserve 0 ->
  //    suspend -> resume -> success, preserving caller errno throughout.
  reset_scripts();
  read_script[0] = SLEEP_YIELD_RC;
  read_script[1] = SLEEP_YIELD_RC;
  read_script[2] = 0;
  read_script_len = 3;
  reserve_script[0] = -EAGAIN;
  reserve_script[1] = 0;
  reserve_script_len = 2;
  read_payload = "woke!";
  errno = SENTINEL_ERRNO;
  got = read(TEST_FD, buf, sizeof(buf));
  check("read yield+refusal+resume count", got == 5);
  check("read yield+refusal+resume data", memcmp(buf, "woke!", 5) == 0);
  check("read yield+refusal+resume keeps errno", errno == SENTINEL_ERRNO);
  check("read yield+refusal+resume trace", strcmp(trace, "rRrRSMr") == 0);
  check("read arena aligned 16", (last_reserve_arena % 16u) == 0);
  check("read arena len 64 KiB", last_reserve_len == EXPECTED_ARENA_BYTES);
  check("read suspend matches reserve arena",
        last_suspend_arena == last_reserve_arena &&
            (size_t)last_suspend_len == EXPECTED_ARENA_BYTES);

  // 6. readv() yield/resume path.
  reset_scripts();
  read_script[0] = SLEEP_YIELD_RC;
  read_script[1] = 0;
  read_script_len = 2;
  reserve_script[0] = 0;
  reserve_script_len = 1;
  read_payload = "abcdef";
  errno = SENTINEL_ERRNO;
  got = readv(TEST_FD, iov, 2);
  check("readv yield+resume count", got == 6);
  check("readv yield+resume data", memcmp(buf, "abcdef", 6) == 0);
  check("readv yield+resume keeps errno", errno == SENTINEL_ERRNO);
  check("readv trace", strcmp(trace, "rRSMr") == 0);
}

static void test_stdio_fread_paths(void) {
  FILE *f = fdopen(TEST_FD, "r");
  check("fdopen succeeds", f != NULL);
  if (!f) return;

  // 16-byte buffer leaves 8 bytes after UNGET so fread(2) takes __readv_nocancel
  // with iovecs (1, 8) and the subsequent fread(1) on the drained buffer takes
  // __read_nocancel with a single 8-byte iovec.
  char fbuf[16];
  setvbuf(f, fbuf, _IOFBF, sizeof(fbuf));
  reset_scripts();
  read_script[0] = SLEEP_YIELD_RC;
  read_script[1] = 0;
  read_script_len = 2;
  reserve_script[0] = 0;
  reserve_script_len = 1;
  read_payload = "xy";
  char out[4] = {0};
  errno = SENTINEL_ERRNO;
  size_t n = fread(out, 1, 2, f);
  check("buffered fread count", n == 2 && memcmp(out, "xy", 2) == 0);
  check("buffered fread uses readv (1, 8)",
        last_read_iovcnt == 2 && last_read_iov_len[0] == 1 &&
            last_read_iov_len[1] == 8);
  check("buffered fread trace", strcmp(trace, "rRSMr") == 0);
  check("buffered fread keeps errno", errno == SENTINEL_ERRNO);

  reset_scripts();
  read_script[0] = SLEEP_YIELD_RC;
  read_script[1] = 0;
  read_script_len = 2;
  reserve_script[0] = 0;
  reserve_script_len = 1;
  read_payload = "z";
  out[0] = 0;
  errno = SENTINEL_ERRNO;
  n = fread(out, 1, 1, f);
  check("single-byte buffered fread count", n == 1 && out[0] == 'z');
  check("single-byte buffered fread uses single-buffer read (8)",
        last_read_iovcnt == 1 && last_read_iov_len[0] == 8);
  check("single-byte buffered fread trace", strcmp(trace, "rRSMr") == 0);
  check("single-byte buffered fread keeps errno", errno == SENTINEL_ERRNO);
}

static void test_sleep_poll_paths(void) {
  struct pollfd pfd = {.fd = TEST_FD, .events = POLLIN};

  // 1. Unmasked poll() yield -> refusal -> suspend -> resume -> ready.
  reset_scripts();
  poll_script[0] = SLEEP_YIELD_RC;
  poll_script[1] = SLEEP_YIELD_RC;
  poll_script[2] = 0;
  poll_script_len = 3;
  reserve_script[0] = -EAGAIN;
  reserve_script[1] = 0;
  reserve_script_len = 2;
  errno = SENTINEL_ERRNO;
  int rc = poll(&pfd, 1, -1);
  check("unmasked poll ready", rc == 1 && (pfd.revents & POLLIN) != 0);
  check("unmasked poll passes NULL sigmask", !last_poll_had_mask);
  check("unmasked poll keeps errno", errno == SENTINEL_ERRNO);
  check("unmasked poll trace", strcmp(trace, "pRpRSMp") == 0);

  // 2. Masked pselect() with sigmask != NULL.
  sigset_t mask;
  sigemptyset(&mask);
  sigaddset(&mask, SIGUSR1);
  fd_set rfds;
  FD_ZERO(&rfds);
  FD_SET(TEST_FD, &rfds);
  reset_scripts();
  poll_script[0] = SLEEP_YIELD_RC;
  poll_script[1] = 0;
  poll_script_len = 2;
  reserve_script[0] = 0;
  reserve_script_len = 1;
  errno = SENTINEL_ERRNO;
  rc = pselect(TEST_FD + 1, &rfds, NULL, NULL, NULL, &mask);
  check("masked pselect ready", rc == 1 && FD_ISSET(TEST_FD, &rfds));
  check("masked pselect passes non-NULL sigmask",
        last_poll_had_mask && (last_poll_mask & (UINT64_C(1) << (SIGUSR1 - 1))) != 0);
  check("masked pselect keeps errno", errno == SENTINEL_ERRNO);
  check("masked pselect trace", strcmp(trace, "pRSMp") == 0);

  // 3. -EINTR on sleep_ppoll.
  reset_scripts();
  poll_script[0] = -EINTR;
  poll_script_len = 1;
  errno = 0;
  check("poll -EINTR", poll(&pfd, 1, -1) == -1 && errno == EINTR);

  // 4. Positive +1 (fork landing) on sleep_ppoll.
  reset_scripts();
  poll_script[0] = 1;
  poll_script_len = 1;
#ifdef WITH_FORK_LONGJMP
  fork_longjmp_armed = 1;
  if (sigsetjmp(fork_land_env, 0) == 0) {
    (void)poll(&pfd, 1, -1);
    check("poll +1 must invoke fork_longjmp", 0);
  }
  check("poll +1 invoked fork_longjmp once", fork_longjmp_calls == 1);
#else
  errno = 0;
  check("poll +1 without fork_longjmp returns ENOSYS",
        poll(&pfd, 1, -1) == -1 && errno == ENOSYS);
#endif
}

#ifdef __wasi_pthread_exit__
static void test_cancel_window(void) {
  char buf[8];
  reset_scripts();
  read_script[0] = 0;
  read_script_len = 1;
  cancel_pending = 1;
  cancel_acted = 0;
  errno = 0;
  check("read cancel window interrupts before sleep_read",
        read(TEST_FD, buf, sizeof(buf)) == -1 && errno == ECANCELED &&
            cancel_acted == 1 && trace_len == 0);

  struct pollfd pfd = {.fd = TEST_FD, .events = POLLIN};
  reset_scripts();
  poll_script[0] = 0;
  poll_script_len = 1;
  cancel_pending = 1;
  cancel_acted = 0;
  errno = 0;
  check("poll cancel window interrupts before sleep_ppoll",
        poll(&pfd, 1, -1) == -1 && errno == ECANCELED &&
            cancel_acted == 1 && trace_len == 0);
}
#endif

int main(int argc, char **argv) {
  if (argc > 1 && strcmp(argv[1], "trap") == 0) {
    char buf[4];
    reset_scripts();
    read_script[0] = SLEEP_YIELD_RC;
    read_script_len = 1;
    reserve_script[0] = 0;
    reserve_script_len = 1;
    suspend_return = 0;
    (void)read(TEST_FD, buf, sizeof(buf));
    return 1;
  }

  test_sleep_read_paths();
  test_stdio_fread_paths();
  test_sleep_poll_paths();
#ifdef __wasi_pthread_exit__
  test_cancel_window();
#endif

  if (failures != 0) return 1;
  puts("idle sleep ok");
  return 0;
}
