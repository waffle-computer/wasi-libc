#define _GNU_SOURCE
#include "tz-test-util.h"
#include <sys/stat.h>
#include <time.h>

int __real___open_nocancel(const char *path, int oflag, mode_t mode);
int __real_fstat(int fd, struct stat *st);
ssize_t __real___read_nocancel(int fd, void *buf, size_t nbyte);
int __real___close_nocancel(int fd);
void *__real___libc_malloc(size_t n);

static int intercept_tz_io;
static int open_count;
static int open_balance;
static int read_count;
static int require_nonblock_cloexec;
static int fake_fifo_mode;
static size_t short_read_chunk;
static int inject_read_errno;
static size_t shrink_after_bytes;
static int shrink_active;
static off_t fake_stat_size;
static int fake_stat_size_active;
static int fail_malloc_countdown;

int __wrap___open_nocancel(const char *path, int oflag, mode_t mode)
{
	if (!intercept_tz_io) return __real___open_nocancel(path, oflag, mode);
	open_count++;
	if (require_nonblock_cloexec) {
		TZ_CHECK((oflag & O_ACCMODE) == O_RDONLY);
		TZ_CHECK((oflag & O_NONBLOCK) != 0);
		TZ_CHECK((oflag & O_CLOEXEC) != 0);
	}
	int fd = __real___open_nocancel(path, oflag, mode);
	if (fd >= 0) open_balance++;
	return fd;
}

int __wrap_fstat(int fd, struct stat *st)
{
	int rc = __real_fstat(fd, st);
	if (!intercept_tz_io || rc < 0) return rc;
	if (fake_fifo_mode) {
		st->st_mode = (st->st_mode & ~S_IFMT) | S_IFIFO;
	}
	if (fake_stat_size_active) {
		st->st_size = fake_stat_size;
	}
	return rc;
}

ssize_t __wrap___read_nocancel(int fd, void *buf, size_t nbyte)
{
	if (!intercept_tz_io) return __real___read_nocancel(fd, buf, nbyte);
	read_count++;
	if (inject_read_errno) {
		int err = inject_read_errno;
		inject_read_errno = 0;
		errno = err;
		return -1;
	}
	if (shrink_active) {
		if (shrink_after_bytes == 0) return 0;
		if (nbyte > shrink_after_bytes) nbyte = shrink_after_bytes;
		ssize_t n = __real___read_nocancel(fd, buf, nbyte);
		if (n > 0) shrink_after_bytes -= (size_t)n;
		return n;
	}
	if (short_read_chunk > 0 && nbyte > short_read_chunk) {
		nbyte = short_read_chunk;
	}
	return __real___read_nocancel(fd, buf, nbyte);
}

int __wrap___close_nocancel(int fd)
{
	if (intercept_tz_io && fd >= 0) open_balance--;
	return __real___close_nocancel(fd);
}

void *__wrap___libc_malloc(size_t n)
{
	if (fail_malloc_countdown > 0) {
		fail_malloc_countdown--;
		if (fail_malloc_countdown == 0) {
			errno = ENOMEM;
			return NULL;
		}
	}
	return __real___libc_malloc(n);
}

static void check_zone(int want_off, const char *want_name)
{
	time_t epoch = 1705276800;
	struct tm tm;
	int saved = EPROTO;
	errno = saved;
	TZ_CHECK(localtime_r(&epoch, &tm) == &tm);
	TZ_CHECK(errno == saved);
	TZ_CHECK(tm.tm_gmtoff == want_off);
	TZ_CHECK(strcmp(tm.tm_zone, want_name) == 0);
}

int main(void)
{
	const char *p = "/tmp/io.tzif";
	write_simple_tzif(p, 10800, 0, "IOOK", "IOOK-3");
	write_simple_tzif("/etc/localtime", 14400, 0, "LOCA", "LOCA-4");
	write_simple_tzif("/tmp/fifo", 18000, 0, "FIFO", "FIFO-5");

	intercept_tz_io = 1;
	require_nonblock_cloexec = 1;

	/* 1. Zero-I/O inline TZ strings must never call open */
	static const char *const inline_tzs[] = { "", ":", "UTC", "GMT", "EST5EDT", "UTC-5:30" };
	for (size_t i = 0; i < sizeof inline_tzs / sizeof inline_tzs[0]; i++) {
		open_count = 0;
		TZ_CHECK(setenv("TZ", inline_tzs[i], 1) == 0);
		tzset();
		TZ_CHECK(open_count == 0 && open_balance == 0);
	}

	/* 2. Short reads (7 bytes per read) succeed and close fd */
	short_read_chunk = 7;
	read_count = 0;
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	short_read_chunk = 0;
	TZ_CHECK(read_count > 5 && open_balance == 0);
	check_zone(10800, "IOOK");

	/* 3. Nonblocking FIFO rejection at /etc/localtime and TZ="/tmp/fifo".
	 * Real guest mkfifo and fork()+exec fd-cleanup integration tests are deferred to
	 * the upcoming Waffle runtime VFS slice (Wasmtime lacks fork/mkfifo); here we
	 * assert the exact O_RDONLY | O_NONBLOCK | O_CLOEXEC open flags, S_IFIFO
	 * rejection, zero reads, unconditional close(fd), and errno preservation. */
	fake_fifo_mode = 1;
	open_count = 0;
	read_count = 0;
	TZ_CHECK(unsetenv("TZ") == 0);
	int saved = EPROTO;
	errno = saved;
	tzset();
	TZ_CHECK(errno == saved && open_count == 1 && read_count == 0 && open_balance == 0);
	check_zone(0, "UTC");

	open_count = 0;
	read_count = 0;
	TZ_CHECK(setenv("TZ", "/tmp/fifo", 1) == 0);
	errno = saved;
	tzset();
	TZ_CHECK(errno == saved && open_count == 1 && read_count == 0 && open_balance == 0);
	check_zone(0, "UTC");
	fake_fifo_mode = 0;

	/* 4. Shrunk file after fstat -> truncated fails cleanly, valid smaller payload accepted */
	shrink_active = 1;
	shrink_after_bytes = 50;
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	shrink_active = 0;
	TZ_CHECK(open_balance == 0);
	check_zone(0, "UTC");

	fake_stat_size_active = 1;
	fake_stat_size = 4096; /* fstat larger than actual EOF -> validated against actual total */
	tzset();
	fake_stat_size_active = 0;
	TZ_CHECK(open_balance == 0);
	check_zone(10800, "IOOK");

	/* 5. Grown file after fstat -> transient failure (NOT latched!), recovers on next call */
	fake_stat_size_active = 1;
	fake_stat_size = 50;
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	fake_stat_size_active = 0;
	TZ_CHECK(open_balance == 0);
	/* Next localtime_r retries automatically because transient failure did not latch UTC */
	check_zone(10800, "IOOK");
	TZ_CHECK(open_balance == 0);

	/* 6. Transient read errors (EINTR, EAGAIN, EIO) do not latch UTC and recover */
	int errs[] = { EINTR, EAGAIN, EIO };
	for (size_t i = 0; i < 3; i++) {
		TZ_CHECK(setenv("TZ", "UTC", 1) == 0);
		tzset();
		TZ_CHECK(setenv("TZ", p, 1) == 0);
		inject_read_errno = errs[i];
		check_zone(0, "UTC"); /* transient -> UTC for this call, not latched */
		TZ_CHECK(open_balance == 0);
		check_zone(10800, "IOOK"); /* next call retries and succeeds */
		TZ_CHECK(open_balance == 0);
	}

	/* 7. OOM recovery (both read-buffer malloc failure and snapshot malloc failure) */
	for (int nth = 1; nth <= 2; nth++) {
		TZ_CHECK(setenv("TZ", "UTC", 1) == 0);
		tzset();
		TZ_CHECK(setenv("TZ", p, 1) == 0);
		fail_malloc_countdown = nth;
		check_zone(0, "UTC");
		fail_malloc_countdown = 0;
		TZ_CHECK(open_balance == 0);
		check_zone(10800, "IOOK");
		TZ_CHECK(open_balance == 0);
	}

	/* 8. Explicit tzset() rereads same-size, same-mtime in-place replacement */
	intercept_tz_io = 0;
	write_simple_tzif(p, 3600, 0, "AAA", "AAA-1");
	struct stat st_before;
	TZ_CHECK(stat(p, &st_before) == 0);
	intercept_tz_io = 1;
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	check_zone(3600, "AAA");

	intercept_tz_io = 0;
	write_simple_tzif(p, 7200, 0, "BBB", "BBB-2");
	struct timespec times[2] = { st_before.st_atim, st_before.st_mtim };
	TZ_CHECK(utimensat(AT_FDCWD, p, times, 0) == 0);
	struct stat st_after;
	TZ_CHECK(stat(p, &st_after) == 0);
	TZ_CHECK(st_after.st_size == st_before.st_size);
	TZ_CHECK(st_after.st_mtim.tv_sec == st_before.st_mtim.tv_sec);

	intercept_tz_io = 1;
	open_count = 0;
	tzset();
	TZ_CHECK(open_count == 1 && open_balance == 0);
	check_zone(7200, "BBB");

	puts("io-faults ok");
	return 0;
}
