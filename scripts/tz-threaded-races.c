#define _GNU_SOURCE
#include "tz-test-util.h"
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <time.h>

struct tz_snapshot;

int __real___open_nocancel(const char *path, int oflag, mode_t mode);
ssize_t __real___read_nocancel(int fd, void *buf, size_t nbyte);
int __real___close_nocancel(int fd);
void __real___secs_to_zone_snap(const struct tz_snapshot *snap, long long t, int local,
                                int *isdst, int *offset, int64_t *oppoff, const char **zonename);

static _Thread_local int is_worker;
static sem_t worker_paused;
static sem_t worker_resume;

enum race_mode {
	RACE_NONE = 0,
	RACE_PAUSE_AFTER_READ = 1,
	RACE_DELAYED_TRANSIENT = 2,
	RACE_MKTIME_MID = 3,
	RACE_FORK_DURING_READ = 4,
};

static volatile int active_race;
static volatile int pause_armed;
static volatile int paused_fd = -1;
static volatile int paused_fd_oflag;
static volatile int paused_fd_closed;
static volatile int total_reads;
static volatile int32_t fork_resume_ret = 42;

enum { FORK_CHILD_PID = 42 };

int __wrap___open_nocancel(const char *path, int oflag, mode_t mode)
{
	int fd = __real___open_nocancel(path, oflag, mode);
	if (is_worker && active_race == RACE_FORK_DURING_READ && fd >= 0) {
		paused_fd = fd;
		paused_fd_oflag = oflag;
	}
	return fd;
}

ssize_t __wrap___read_nocancel(int fd, void *buf, size_t nbyte)
{
	total_reads++;
	if (!is_worker || !pause_armed) {
		return __real___read_nocancel(fd, buf, nbyte);
	}

	if (active_race == RACE_PAUSE_AFTER_READ) {
		ssize_t n = __real___read_nocancel(fd, buf, nbyte);
		if (n == 0) {
			pause_armed = 0;
			TZ_CHECK(sem_post(&worker_paused) == 0);
			TZ_CHECK(sem_wait(&worker_resume) == 0);
		}
		return n;
	}

	if (active_race == RACE_DELAYED_TRANSIENT) {
		pause_armed = 0;
		TZ_CHECK(sem_post(&worker_paused) == 0);
		TZ_CHECK(sem_wait(&worker_resume) == 0);
		errno = EIO;
		return -1;
	}

	if (active_race == RACE_FORK_DURING_READ) {
		pause_armed = 0;
		TZ_CHECK(sem_post(&worker_paused) == 0);
		TZ_CHECK(sem_wait(&worker_resume) == 0);
		return __real___read_nocancel(fd, buf, nbyte);
	}

	return __real___read_nocancel(fd, buf, nbyte);
}

int __wrap___close_nocancel(int fd)
{
	if (fd >= 0 && fd == paused_fd) paused_fd_closed = 1;
	return __real___close_nocancel(fd);
}

void __wrap___secs_to_zone_snap(const struct tz_snapshot *snap, long long t, int local,
                                int *isdst, int *offset, int64_t *oppoff, const char **zonename)
{
	__real___secs_to_zone_snap(snap, t, local, isdst, offset, oppoff, zonename);
	if (is_worker && active_race == RACE_MKTIME_MID && local == 1 && pause_armed) {
		pause_armed = 0;
		TZ_CHECK(sem_post(&worker_paused) == 0);
		TZ_CHECK(sem_wait(&worker_resume) == 0);
	}
}

int32_t __waffle_rp_signal(int32_t sig, int32_t mode)
{
	(void)sig;
	(void)mode;
	return 0;
}

int32_t __waffle_rp_fork_reserve(void) { return 0; }

int32_t __wafflify_suspend(int32_t arena, int32_t len)
{
	(void)arena;
	(void)len;
	return 1;
}

int32_t __waffle_rp_fork_resume(void) { return fork_resume_ret; }

struct worker_result {
	int gmtoff;
	char zone[16];
	time_t mk_epoch;
};

static void *worker_localtime(void *arg)
{
	struct worker_result *res = arg;
	time_t epoch = 1705276800;
	struct tm tm;
	is_worker = 1;
	TZ_CHECK(localtime_r(&epoch, &tm) == &tm);
	is_worker = 0;
	res->gmtoff = tm.tm_gmtoff;
	strncpy(res->zone, tm.tm_zone, sizeof res->zone - 1);
	res->zone[sizeof res->zone - 1] = '\0';
	return NULL;
}

static void *worker_mktime(void *arg)
{
	struct worker_result *res = arg;
	struct tm tm = {
		.tm_year = 124,
		.tm_mon = 0,
		.tm_mday = 15,
		.tm_hour = 1,
		.tm_min = 0,
		.tm_sec = 0,
		.tm_isdst = -1,
	};
	is_worker = 1;
	res->mk_epoch = mktime(&tm);
	is_worker = 0;
	res->gmtoff = tm.tm_gmtoff;
	strncpy(res->zone, tm.tm_zone, sizeof res->zone - 1);
	res->zone[sizeof res->zone - 1] = '\0';
	return NULL;
}

static void check_current_zone(int want_off, const char *want_name)
{
	time_t epoch = 1705276800;
	struct tm tm;
	TZ_CHECK(localtime_r(&epoch, &tm) == &tm);
	TZ_CHECK(tm.tm_gmtoff == want_off);
	TZ_CHECK(strcmp(tm.tm_zone, want_name) == 0);
}

static void run_stale_cold_load(void)
{
	write_simple_tzif("/etc/localtime", 3600, 0, "ZAA", "ZAA-1");
	TZ_CHECK(unsetenv("TZ") == 0);

	active_race = RACE_PAUSE_AFTER_READ;
	pause_armed = 1;

	pthread_t w;
	struct worker_result res = { 0 };
	TZ_CHECK(pthread_create(&w, NULL, worker_localtime, &res) == 0);
	TZ_CHECK(sem_wait(&worker_paused) == 0);

	/* Replace /etc/localtime with B and complete explicit tzset() while worker holds stale A */
	write_simple_tzif("/etc/localtime", 7200, 0, "ZBB", "ZBB-2");
	tzset();
	check_current_zone(7200, "ZBB");

	/* Resume worker: stale A must be discarded and never overwrite B */
	TZ_CHECK(sem_post(&worker_resume) == 0);
	TZ_CHECK(pthread_join(w, NULL) == 0);
	active_race = RACE_NONE;

	TZ_CHECK(res.gmtoff == 7200 && strcmp(res.zone, "ZBB") == 0);
	check_current_zone(7200, "ZBB");
	TZ_CHECK(strcmp(tzname[0], "ZBB") == 0);
}

static void run_delayed_transient_failure(void)
{
	write_simple_tzif("/etc/localtime", 3600, 0, "ZAA", "ZAA-1");
	TZ_CHECK(unsetenv("TZ") == 0);

	active_race = RACE_DELAYED_TRANSIENT;
	pause_armed = 1;

	pthread_t w;
	struct worker_result res = { 0 };
	TZ_CHECK(pthread_create(&w, NULL, worker_localtime, &res) == 0);
	TZ_CHECK(sem_wait(&worker_paused) == 0);

	/* Main replaces /etc/localtime with B and commits B via explicit tzset() */
	write_simple_tzif("/etc/localtime", 10800, 0, "ZCC", "ZCC-3");
	tzset();
	check_current_zone(10800, "ZCC");

	/* Resume worker: delayed EIO must be discarded without invalidating B */
	TZ_CHECK(sem_post(&worker_resume) == 0);
	TZ_CHECK(pthread_join(w, NULL) == 0);
	active_race = RACE_NONE;

	TZ_CHECK(res.gmtoff == 10800 && strcmp(res.zone, "ZCC") == 0);
	int reads_before = total_reads;
	check_current_zone(10800, "ZCC");
	TZ_CHECK(total_reads == reads_before); /* B stayed loaded (cache hit, zero reread) */
}

static void run_mktime_single_snapshot(void)
{
	write_simple_tzif("/etc/localtime", 3600, 0, "ZAA", "ZAA-1");
	TZ_CHECK(unsetenv("TZ") == 0);
	tzset();

	active_race = RACE_MKTIME_MID;
	pause_armed = 1;

	pthread_t w;
	struct worker_result res = { 0 };
	TZ_CHECK(pthread_create(&w, NULL, worker_mktime, &res) == 0);
	TZ_CHECK(sem_wait(&worker_paused) == 0);

	/* Reload to zone B (+18000) between mktime phase 1 and phase 2 */
	write_simple_tzif("/etc/localtime", 18000, 0, "ZBB", "ZBB-5");
	tzset();
	check_current_zone(18000, "ZBB");

	/* Resume worker: phase 2 must finish on snapshot A (+3600, "ZAA") */
	TZ_CHECK(sem_post(&worker_resume) == 0);
	TZ_CHECK(pthread_join(w, NULL) == 0);
	active_race = RACE_NONE;

	/* 2024-01-15 01:00:00 +01:00 == 2024-01-15 00:00:00 UTC == 1705276800 */
	TZ_CHECK(res.mk_epoch == 1705276800);
	TZ_CHECK(res.gmtoff == 3600 && strcmp(res.zone, "ZAA") == 0);
	check_current_zone(18000, "ZBB");
}

static void *worker_tzset(void *arg)
{
	(void)arg;
	is_worker = 1;
	tzset();
	is_worker = 0;
	return NULL;
}

static void run_displaced_explicit_tzset(void)
{
	write_simple_tzif("/etc/localtime", 3600, 0, "OLD", "OLD-1");
	TZ_CHECK(unsetenv("TZ") == 0);
	tzset();

	active_race = RACE_PAUSE_AFTER_READ;
	pause_armed = 1;

	pthread_t w;
	TZ_CHECK(pthread_create(&w, NULL, worker_tzset, NULL) == 0);
	TZ_CHECK(sem_wait(&worker_paused) == 0);

	/* Main replaces /etc/localtime with NEW and commits via explicit tzset() */
	write_simple_tzif("/etc/localtime", 14400, 0, "NEW", "NEW-4");
	tzset();
	check_current_zone(14400, "NEW");

	/* Write a third distinct value V3 before resuming displaced worker to prove
	 * the displaced explicit tzset() genuinely rereads rather than keeping NEW. */
	write_simple_tzif("/etc/localtime", 21600, 0, "TV3", "<TV3>-6");

	/* Resume displaced explicit tzset(): must discard OLD, reread, and publish V3 */
	TZ_CHECK(sem_post(&worker_resume) == 0);
	TZ_CHECK(pthread_join(w, NULL) == 0);
	active_race = RACE_NONE;

	check_current_zone(21600, "TV3");
	TZ_CHECK(strcmp(tzname[0], "TV3") == 0);
}

static void run_fork_during_read(int child_branch)
{
	write_simple_tzif("/etc/localtime", 14400, 0, "FRK", "FRK-4");
	TZ_CHECK(unsetenv("TZ") == 0);

	paused_fd = -1;
	paused_fd_oflag = 0;
	paused_fd_closed = 0;
	active_race = RACE_FORK_DURING_READ;
	pause_armed = 1;
	fork_resume_ret = child_branch ? 0 : FORK_CHILD_PID;

	pthread_t w;
	struct worker_result res = { 0 };
	TZ_CHECK(pthread_create(&w, NULL, worker_localtime, &res) == 0);
	TZ_CHECK(sem_wait(&worker_paused) == 0);

	/* Worker is paused inside real __read_nocancel with __waffle_tz_lock unlocked */
	TZ_CHECK(paused_fd >= 0);
	TZ_CHECK((paused_fd_oflag & (O_NONBLOCK | O_CLOEXEC)) == (O_NONBLOCK | O_CLOEXEC));

	pid_t pid = fork();
	if (child_branch) {
		TZ_CHECK(pid == 0);
		/* In child: sibling vanished, lock was reset, child can load TZ cleanly */
		active_race = RACE_NONE;
		check_current_zone(14400, "FRK");
		_exit(0);
	}

	TZ_CHECK(pid == FORK_CHILD_PID);
	TZ_CHECK(sem_post(&worker_resume) == 0);
	TZ_CHECK(pthread_join(w, NULL) == 0);
	active_race = RACE_NONE;

	TZ_CHECK(paused_fd_closed == 1);
	TZ_CHECK(res.gmtoff == 14400 && strcmp(res.zone, "FRK") == 0);
	check_current_zone(14400, "FRK");
}

int main(int argc, char **argv)
{
	if (argc < 2) return 2;
	TZ_CHECK(sem_init(&worker_paused, 0, 0) == 0);
	TZ_CHECK(sem_init(&worker_resume, 0, 0) == 0);

	const char *mode = argv[1];
	if (strcmp(mode, "stale-cold") == 0) {
		run_stale_cold_load();
		puts("stale-cold ok");
	} else if (strcmp(mode, "delayed-transient") == 0) {
		run_delayed_transient_failure();
		puts("delayed-transient ok");
	} else if (strcmp(mode, "mktime-snap") == 0) {
		run_mktime_single_snapshot();
		puts("mktime-snap ok");
	} else if (strcmp(mode, "displaced-tzset") == 0) {
		run_displaced_explicit_tzset();
		puts("displaced-tzset ok");
	} else if (strcmp(mode, "fork-parent") == 0) {
		run_fork_during_read(0);
		puts("fork-parent ok");
	} else if (strcmp(mode, "fork-child") == 0) {
		run_fork_during_read(1);
	} else {
		return 2;
	}

	TZ_CHECK(sem_destroy(&worker_paused) == 0);
	TZ_CHECK(sem_destroy(&worker_resume) == 0);
	return 0;
}
