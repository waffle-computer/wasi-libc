// Conformance checks for tagged stdio dispatch and 2-arg qsort specialization, for
// scripts/stdio-dispatch.sh. Runs sub-modes via argv[1] so stdout starts untouched in
// the stdout-buffering and freopen(stdout) cases.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdio_ext.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>

// qsort_r is defined in libc.a (weak alias of __qsort_r) though omitted from WASI's stdlib.h.
void qsort_r(void *, size_t, size_t, int (*)(const void *, const void *, void *), void *);

#define CHECK(cond) check(cond, #cond, __LINE__)

static const char *current_case = "main";

static void check(int ok, const char *expr, int line) {
  if (ok) return;
  fprintf(stderr, "FAIL %s line %d: %s (errno=%d)\n", current_case, line, expr, errno);
  exit(1);
}

// --- fopencookie ---

struct cookie_state {
  char data[256];
  size_t len;
  size_t pos;
  int fail_read;
  int fail_write;
  int fail_seek;
  int close_ret;
  int closed;
  int reads;
  int writes;
  int seeks;
};

static ssize_t test_cookie_read(void *cookie, char *buf, size_t size) {
  struct cookie_state *st = cookie;
  st->reads++;
  if (st->fail_read) {
    errno = EIO;
    return -1;
  }
  if (st->pos >= st->len) return 0;
  size_t avail = st->len - st->pos;
  if (size > avail) size = avail;
  memcpy(buf, st->data + st->pos, size);
  st->pos += size;
  return (ssize_t)size;
}

static ssize_t test_cookie_write(void *cookie, const char *buf, size_t size) {
  struct cookie_state *st = cookie;
  st->writes++;
  if (st->fail_write) {
    errno = ENOSPC;
    return -1;
  }
  if (st->pos + size > sizeof st->data) {
    errno = ENOSPC;
    return -1;
  }
  memcpy(st->data + st->pos, buf, size);
  st->pos += size;
  if (st->pos > st->len) st->len = st->pos;
  return (ssize_t)size;
}

static int test_cookie_seek(void *cookie, off_t *offset, int whence) {
  struct cookie_state *st = cookie;
  st->seeks++;
  if (st->fail_seek) {
    errno = ESPIPE;
    return -1;
  }
  off_t base = 0;
  if (whence == SEEK_CUR) base = (off_t)st->pos;
  else if (whence == SEEK_END) base = (off_t)st->len;
  else if (whence != SEEK_SET) {
    errno = EINVAL;
    return -1;
  }
  off_t next = base + *offset;
  if (next < 0 || (size_t)next > sizeof st->data) {
    errno = EINVAL;
    return -1;
  }
  st->pos = (size_t)next;
  *offset = next;
  return 0;
}

static int test_cookie_close(void *cookie) {
  struct cookie_state *st = cookie;
  st->closed++;
  if (st->close_ret) errno = EBADF;
  return st->close_ret;
}

static void test_fopencookie(void) {
  current_case = "fopencookie";
  struct cookie_state st;
  memset(&st, 0, sizeof st);
  cookie_io_functions_t fns = {
    .read = test_cookie_read,
    .write = test_cookie_write,
    .seek = test_cookie_seek,
    .close = test_cookie_close,
  };

  FILE *f = fopencookie(&st, "w+", fns);
  CHECK(f != NULL);
  CHECK(fwrite("hello ", 1, 6, f) == 6);
  CHECK(fprintf(f, "world %d", 42) == 8);
  CHECK(fflush(f) == 0);
  CHECK(st.len == 14 && memcmp(st.data, "hello world 42", 14) == 0);

  CHECK(fseek(f, 6, SEEK_SET) == 0);
  CHECK(ftell(f) == 6);
  char out[32] = {0};
  CHECK(fread(out, 1, 8, f) == 8);
  CHECK(memcmp(out, "world 42", 8) == 0);
  CHECK(fgetc(f) == EOF && feof(f));

  clearerr(f);
  CHECK(fseek(f, -2, SEEK_END) == 0);
  CHECK(ftell(f) == 12);
  CHECK(fseek(f, -6, SEEK_CUR) == 0);
  CHECK(ftell(f) == 6);

  // Error paths: read, write, seek, close.
  st.fail_read = 1;
  errno = 0;
  CHECK(fread(out, 1, 4, f) == 0 && ferror(f) && errno == EIO);
  clearerr(f);
  st.fail_read = 0;

  st.fail_seek = 1;
  errno = 0;
  CHECK(fseek(f, 0, SEEK_SET) == -1 && errno == ESPIPE);
  st.fail_seek = 0;

  st.fail_write = 1;
  errno = 0;
  CHECK(fputc('!', f) == '!');
  CHECK(fflush(f) == EOF && ferror(f) && errno == ENOSPC);
  clearerr(f);
  st.fail_write = 0;

  st.close_ret = -1;
  errno = 0;
  CHECK(fclose(f) != 0 && st.closed == 1 && errno == EBADF);

  // NULL callback behaviors.
  cookie_io_functions_t null_fns = {0};
  FILE *nf = fopencookie(NULL, "r+", null_fns);
  CHECK(nf != NULL);
  CHECK(fwrite("discard", 1, 7, nf) == 7);
  CHECK(fflush(nf) == 0);
  errno = 0;
  CHECK(fseek(nf, 0, SEEK_SET) == -1 && errno == ENOTSUP);
  CHECK(fread(out, 1, 1, nf) == 0 && ferror(nf));
  CHECK(fclose(nf) == 0);
}

// --- fmemopen ---

static void test_fmemopen(void) {
  current_case = "fmemopen";
  char buf[32];
  memset(buf, 'X', sizeof buf);
  FILE *f = fmemopen(buf, sizeof buf, "w+");
  CHECK(f != NULL);
  CHECK(fputs("alpha-beta", f) >= 0);
  CHECK(fflush(f) == 0);
  CHECK(ftell(f) == 10);
  CHECK(fseek(f, 6, SEEK_SET) == 0);
  char word[16] = {0};
  CHECK(fread(word, 1, 4, f) == 4 && strcmp(word, "beta") == 0);
  CHECK(fgetc(f) == EOF && feof(f));

  // Overflow past buffer size reports ENOSPC on flush.
  CHECK(fseek(f, 0, SEEK_SET) == 0);
  char big[40];
  memset(big, 'Z', sizeof big);
  errno = 0;
  CHECK(fwrite(big, 1, sizeof big, f) == sizeof big);
  CHECK(fflush(f) == EOF && ferror(f) && errno == ENOSPC);
  CHECK(fclose(f) == 0);

  // Library-owned buffer (NULL) in "r+" / "w+" mode.
  FILE *owned = fmemopen(NULL, 64, "w+");
  CHECK(owned != NULL);
  CHECK(fprintf(owned, "owned=%d", 99) == 8);
  CHECK(fseek(owned, 0, SEEK_SET) == 0);
  char check_buf[16] = {0};
  CHECK(fgets(check_buf, sizeof check_buf, owned) == check_buf);
  CHECK(strcmp(check_buf, "owned=99") == 0);
  CHECK(fclose(owned) == 0);
}

// --- open_memstream & open_wmemstream ---

static void test_memstreams(void) {
  current_case = "open_memstream";
  char *mbuf = NULL;
  size_t msize = 999;
  FILE *ms = open_memstream(&mbuf, &msize);
  CHECK(ms != NULL);
  CHECK(fprintf(ms, "prefix:") == 7);
  for (int i = 0; i < 150; i++) CHECK(fputs("0123456789", ms) >= 0);
  CHECK(fflush(ms) == 0);
  CHECK(mbuf != NULL && msize == 7 + 1500);
  CHECK(memcmp(mbuf, "prefix:0123456789", 17) == 0);

  CHECK(fseek(ms, 0, SEEK_SET) == 0);
  CHECK(ftell(ms) == 0);
  CHECK(fwrite("PREFIX", 1, 6, ms) == 6);
  CHECK(fclose(ms) == 0);
  CHECK(msize == 6 && memcmp(mbuf, "PREFIX:0123456789", 17) == 0);
  free(mbuf);

  current_case = "open_wmemstream";
  wchar_t *wbuf = NULL;
  size_t wsize = 999;
  FILE *wms = open_wmemstream(&wbuf, &wsize);
  CHECK(wms != NULL);
  CHECK(fwprintf(wms, L"wide=%d", 123) == 8);
  CHECK(fputwc(L'!', wms) == L'!');
  CHECK(fflush(wms) == 0);
  CHECK(wbuf != NULL && wsize == 9 && wcscmp(wbuf, L"wide=123!") == 0);
  CHECK(fseek(wms, 5, SEEK_SET) == 0);
  CHECK(ftell(wms) == 5);
  CHECK(fwprintf(wms, L"456") == 3);
  CHECK(fclose(wms) == 0);
  CHECK(wsize == 8 && wcsncmp(wbuf, L"wide=456!", 9) == 0);
  free(wbuf);
}

// --- vsnprintf / vsscanf / vswprintf / vswscanf ---

static int call_vsnprintf(char *buf, size_t n, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vsnprintf(buf, n, fmt, ap);
  va_end(ap);
  return r;
}

static int call_vsscanf(const char *src, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vsscanf(src, fmt, ap);
  va_end(ap);
  return r;
}

static int call_vswprintf(wchar_t *buf, size_t n, const wchar_t *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vswprintf(buf, n, fmt, ap);
  va_end(ap);
  return r;
}

static int call_vswscanf(const wchar_t *src, const wchar_t *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vswscanf(src, fmt, ap);
  va_end(ap);
  return r;
}

static void test_string_and_wide_streams(void) {
  current_case = "vsnprintf_vsscanf";
  char small[8];
  CHECK(call_vsnprintf(NULL, 0, "hello %d", 12345) == 11);
  CHECK(call_vsnprintf(small, sizeof small, "hello %d", 12345) == 11);
  CHECK(strcmp(small, "hello 1") == 0);

  // > 256-byte string input exercises string_read refill.
  char long_in[400];
  memset(long_in, ' ', 300);
  memcpy(long_in + 300, "42 777", 7);
  int a = 0, b = 0;
  CHECK(call_vsscanf(long_in, "%d %d", &a, &b) == 2 && a == 42 && b == 777);

  current_case = "vswprintf_vswscanf";
  // > 256-byte wide output exercises sw_write flush.
  wchar_t wfill[320];
  for (int i = 0; i < 310; i++) wfill[i] = L'a';
  wfill[310] = 0;
  wchar_t wout[400];
  int wn = call_vswprintf(wout, 400, L"%ls:%d", wfill, 88);
  CHECK(wn == 313 && wout[310] == L':' && wout[311] == L'8' && wout[312] == L'8');

  wchar_t wtiny[4];
  errno = 0;
  CHECK(call_vswprintf(wtiny, 4, L"overflow") == -1 && errno == EOVERFLOW);

  // > 256-byte wide input exercises wstring_read refill.
  wchar_t wlong_in[360];
  for (int i = 0; i < 300; i++) wlong_in[i] = L' ';
  wcscpy(wlong_in + 300, L"314 271");
  int wa = 0, wb = 0;
  CHECK(call_vswscanf(wlong_in, L"%d %d", &wa, &wb) == 2 && wa == 314 && wb == 271);
}

// --- wcstol / wcstod ---

static void test_wcsto(void) {
  current_case = "wcsto";
  // > 64-char numeric literal exercises __wasi_stdio_wcsto_read refill.
  wchar_t long_num[96];
  long_num[0] = L' ';
  long_num[1] = L'\t';
  for (int i = 2; i < 82; i++) long_num[i] = L'0';
  wcscpy(long_num + 82, L"12345z");
  wchar_t *end = NULL;
  CHECK(wcstol(long_num, &end, 10) == 12345L && end == long_num + 87 && *end == L'z');

  // Non-ASCII character terminates conversion cleanly.
  wchar_t non_ascii[] = {L' ', L'4', L'2', (wchar_t)0x00e9, L'9', 0};
  CHECK(wcstoul(non_ascii, &end, 10) == 42UL && end == non_ascii + 3);
  CHECK(wcstoll(L" -0x1f!", &end, 0) == -31LL && *end == L'!');

  // Empty string leaves endptr at start.
  const wchar_t *empty = L"   ";
  CHECK(wcstol(empty, &end, 10) == 0L && end == empty);

  // wcstod / wcstof with > 64-char mantissa/zeros and exponent.
  wchar_t long_flt[96];
  for (int i = 0; i < 70; i++) long_flt[i] = L'0';
  wcscpy(long_flt + 70, L"12.5e2!");
  double dv = wcstod(long_flt, &end);
  CHECK(fabs(dv - 1250.0) < 1e-9 && *end == L'!');
  float fv = wcstof(L"  -3.25#", &end);
  CHECK(fabsf(fv - (-3.25f)) < 1e-6f && *end == L'#');
}

// --- vdprintf & freopen (file-to-file) ---

static int call_vdprintf(int fd, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int r = vdprintf(fd, fmt, ap);
  va_end(ap);
  return r;
}

static void test_vdprintf_and_freopen(void) {
  current_case = "vdprintf";
  int fd = open("vdprintf.txt", O_RDWR | O_CREAT | O_TRUNC, 0600);
  CHECK(fd >= 0);
  CHECK(call_vdprintf(fd, "v=%d %s", 7, "ok") == 6);
  CHECK(lseek(fd, 0, SEEK_SET) == 0);
  char buf[32] = {0};
  CHECK(read(fd, buf, sizeof buf) == 6 && strcmp(buf, "v=7 ok") == 0);
  CHECK(close(fd) == 0);

  current_case = "freopen_file";
  FILE *f = fopen("freopen-a.txt", "w");
  CHECK(f != NULL);
  CHECK(fputs("file-a", f) >= 0);
  FILE *f2 = freopen("freopen-b.txt", "w+", f);
  CHECK(f2 == f);
  CHECK(fputs("file-b", f2) >= 0);
  CHECK(fseek(f2, 0, SEEK_SET) == 0);
  memset(buf, 0, sizeof buf);
  CHECK(fread(buf, 1, sizeof buf, f2) == 6 && strcmp(buf, "file-b") == 0);
  CHECK(fclose(f2) == 0);

  FILE *fa = fopen("freopen-a.txt", "r");
  CHECK(fa != NULL);
  memset(buf, 0, sizeof buf);
  CHECK(fread(buf, 1, sizeof buf, fa) == 6 && strcmp(buf, "file-a") == 0);
  CHECK(fclose(fa) == 0);
}

// --- qsort (2-arg) & qsort_r (3-arg) ---

struct wide_item {
  int key;
  unsigned char pad[276];
};

struct sort_ctx {
  int dir;
  int calls;
};

static int cmp_int_2(const void *a, const void *b) {
  int x = *(const int *)a;
  int y = *(const int *)b;
  return (x > y) - (x < y);
}

static int cmp_wide_2(const void *a, const void *b) {
  const struct wide_item *x = a;
  const struct wide_item *y = b;
  return (x->key > y->key) - (x->key < y->key);
}

static int cmp_int_r(const void *a, const void *b, void *arg) {
  struct sort_ctx *ctx = arg;
  ctx->calls++;
  int x = *(const int *)a;
  int y = *(const int *)b;
  int diff = (x > y) - (x < y);
  return diff * ctx->dir;
}

static void check_sorted_ints(const int *arr, size_t n, int dir) {
  for (size_t i = 1; i < n; i++) {
    if (dir > 0) CHECK(arr[i - 1] <= arr[i]);
    else CHECK(arr[i - 1] >= arr[i]);
  }
}

static void test_qsort_and_qsort_r(void) {
  current_case = "qsort";
  int empty[1] = {77};
  qsort(empty, 0, sizeof(int), cmp_int_2);
  CHECK(empty[0] == 77);
  qsort(empty, 1, sizeof(int), cmp_int_2);
  CHECK(empty[0] == 77);

  // 500 pseudo-random ints with duplicates.
  int nums[500];
  uint32_t seed = 0x12345678U;
  for (size_t i = 0; i < 500; i++) {
    seed = seed * 1664525U + 1013904223U;
    nums[i] = (int)(seed % 137U) - 68;
  }
  qsort(nums, 500, sizeof(int), cmp_int_2);
  check_sorted_ints(nums, 500, 1);

  // Wide items (> 256 B) exercise multi-pass cycle().
  struct wide_item wide[40];
  for (int i = 0; i < 40; i++) {
    wide[i].key = (i * 17) % 40;
    memset(wide[i].pad, (unsigned char)(wide[i].key ^ 0x5a), sizeof wide[i].pad);
  }
  qsort(wide, 40, sizeof wide[0], cmp_wide_2);
  for (int i = 0; i < 40; i++) {
    CHECK(wide[i].key == i);
    CHECK(wide[i].pad[0] == (unsigned char)(i ^ 0x5a));
    CHECK(wide[i].pad[275] == (unsigned char)(i ^ 0x5a));
  }

  current_case = "qsort_r";
  struct sort_ctx ctx = {.dir = -1, .calls = 0};
  qsort_r(nums, 500, sizeof(int), cmp_int_r, &ctx);
  CHECK(ctx.calls > 0);
  check_sorted_ints(nums, 500, -1);

  ctx.dir = 1;
  ctx.calls = 0;
  qsort_r(nums, 500, sizeof(int), cmp_int_r, &ctx);
  CHECK(ctx.calls > 0);
  check_sorted_ints(nums, 500, 1);
}

// --- stdout first-write transition & freopen(stdout) ---

static void test_stdout_default_transition(void) {
  current_case = "stdout_default";
  // Before first write, stdout starts line-buffered (__STDIO_OP_STDOUT).
  CHECK(__flbf(stdout) != 0);
  CHECK(fputs("line1\n", stdout) >= 0);
  // Redirected to a non-tty file/pipe, __stdout_write clears lbf and switches to __STDIO_OP_FD.
  CHECK(__flbf(stdout) == 0);
  CHECK(fputs("line2\n", stdout) >= 0);
  CHECK(fflush(stdout) == 0);
}

static void test_stdout_setvbuf_transition(void) {
  current_case = "stdout_setvbuf";
  CHECK(setvbuf(stdout, NULL, _IOLBF, 0) == 0);
  CHECK(__flbf(stdout) != 0);
  CHECK(fputs("kept-lbf\n", stdout) >= 0);
  // F_SVB prevents __stdout_write from clearing lbf while still switching to __STDIO_OP_FD.
  CHECK(__flbf(stdout) != 0);
  CHECK(fflush(stdout) == 0);
}

static void test_freopen_stdout(void) {
  current_case = "freopen_stdout";
  // Untouched stdout starts line-buffered (__STDIO_OP_STDOUT).
  CHECK(__flbf(stdout) != 0);
  // freopen untouched stdout transfers ops from __STDIO_OP_STDOUT to __STDIO_OP_FD
  // while leaving lbf intact (musl freopen does not overwrite f->lbf).
  FILE *r = freopen("stdout-reopen.txt", "w", stdout);
  CHECK(r == stdout);
  CHECK(__flbf(stdout) != 0);
  CHECK(printf("redirected=%d", 55) == 13);
  CHECK(fflush(stdout) == 0);
  // Because ops switched to __STDIO_OP_FD, __stdout_write must not run on flush;
  // a stale __STDIO_OP_STDOUT tag would clear lbf to -1 on a regular file.
  CHECK(__flbf(stdout) != 0);
  FILE *in = fopen("stdout-reopen.txt", "r");
  CHECK(in != NULL);
  char buf[32] = {0};
  CHECK(fread(buf, 1, sizeof buf, in) == 13 && strcmp(buf, "redirected=55") == 0);
  CHECK(fclose(in) == 0);
}

int main(int argc, char **argv) {
  const char *mode = argc > 1 ? argv[1] : "all";
  if (strcmp(mode, "all") == 0) {
    test_fopencookie();
    test_fmemopen();
    test_memstreams();
    test_string_and_wide_streams();
    test_wcsto();
    test_vdprintf_and_freopen();
    test_qsort_and_qsort_r();
    puts("all ok");
    return 0;
  }
  if (strcmp(mode, "stdout-default") == 0) {
    test_stdout_default_transition();
    return 0;
  }
  if (strcmp(mode, "stdout-setvbuf") == 0) {
    test_stdout_setvbuf_transition();
    return 0;
  }
  if (strcmp(mode, "freopen-stdout") == 0) {
    test_freopen_stdout();
    return 0;
  }
  fprintf(stderr, "unknown mode: %s\n", mode);
  return 2;
}
