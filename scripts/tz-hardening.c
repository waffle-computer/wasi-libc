#define _GNU_SOURCE
#include "tz-test-util.h"
#include <limits.h>
#include <time.h>
#include <wchar.h>

static void expect_zone_at_line(int line, time_t epoch, int want_off, int want_dst, const char *want_name)
{
	struct tm tm;
	int saved = EPROTO;
	errno = saved;
	if (localtime_r(&epoch, &tm) != &tm || errno != saved) {
		fprintf(stderr, "FAIL line %d: localtime_r failed (errno=%d)\n", line, errno);
		abort();
	}
	if (tm.tm_gmtoff != want_off || tm.tm_isdst != want_dst ||
	    !tm.tm_zone || strcmp(tm.tm_zone, want_name) != 0) {
		fprintf(stderr,
		        "FAIL line %d: epoch=%lld got(off=%d dst=%d name='%s') want(off=%d dst=%d name='%s')\n",
		        line, (long long)epoch, tm.tm_gmtoff, tm.tm_isdst,
		        tm.tm_zone ? tm.tm_zone : "(null)", want_off, want_dst, want_name);
		abort();
	}
}

#define expect_zone_at(epoch, off, dst, name) expect_zone_at_line(__LINE__, (epoch), (off), (dst), (name))

static void expect_utc_fallback(const char *tz_val)
{
	TZ_CHECK(setenv("TZ", tz_val, 1) == 0);
	int saved = EPROTO;
	errno = saved;
	tzset();
	TZ_CHECK(errno == saved);
	expect_zone_at(1705276800, 0, 0, "UTC");
	TZ_CHECK(timezone == 0 && daylight == 0);
	TZ_CHECK(tzname[0] && strcmp(tzname[0], "UTC") == 0);
}

static void test_whole_seconds(void)
{
	const time_t epoch = 0;
	struct tm tm = { .__tm_nsec = 1 };
	TZ_CHECK(gmtime_r(&epoch, &tm) == &tm);
	TZ_CHECK(tm.__tm_nsec == 0);
	tm.__tm_nsec = 1;
	TZ_CHECK(timegm(&tm) == epoch);
	TZ_CHECK(tm.__tm_nsec == 0);

	tm.__tm_nsec = 1;
	TZ_CHECK(localtime_r(&epoch, &tm) == &tm);
	TZ_CHECK(tm.__tm_nsec == 0);
	tm.__tm_nsec = 1;
	TZ_CHECK(mktime(&tm) == epoch);
	TZ_CHECK(tm.__tm_nsec == 0);
}

static void test_v1_v2_v3_valid_and_malformed(void)
{
	static unsigned char buf[66000];
	static unsigned char bad[4096];
	const char *p = "/tmp/test.tzif";

	/* Valid v1 TZif (no footer): pre-trans, between, post-trans */
	int64_t t1[] = { 1000000, 2000000 };
	uint8_t idx1[] = { 1, 2 };
	struct tz_tt_spec tt1[] = {
		{ 1800, 0, "PRE" },
		{ 3600, 0, "MID" },
		{ 7200, 1, "PST" },
	};
	struct tz_build_spec s1 = { '\0', 2, t1, idx1, 3, tt1, NULL };
	size_t n1 = build_tzif_bytes(buf, sizeof buf, &s1);
	write_file_bytes(p, buf, n1);
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	expect_zone_at(999999, 1800, 0, "PRE");
	expect_zone_at(1000000, 3600, 0, "MID");
	expect_zone_at(2000000, 7200, 1, "PST");
	expect_zone_at(9000000, 7200, 1, "PST");

	/* Exact 65,536-byte valid v1 file (padded via valid charcnt NULs) */
	struct tz_tt_spec tt_max = { 5400, 0, "MAXSZ" };
	struct tz_build_spec s_max = { '\0', 0, NULL, NULL, 1, &tt_max, NULL };
	size_t base_len = build_tzif_bytes(buf, sizeof buf, &s_max);
	TZ_CHECK(base_len < 65536);
	size_t extra = 65536 - base_len;
	memset(buf + base_len, 0, extra);
	put_be32(buf + 40, (uint32_t)(6 + extra));
	write_file_bytes(p, buf, 65536);
	tzset();
	expect_zone_at(1705276800, 5400, 0, "MAXSZ");

	/* Oversized 65,537-byte file rejected cleanly to UTC */
	buf[65536] = 0;
	put_be32(buf + 40, (uint32_t)(6 + extra + 1));
	write_file_bytes(p, buf, 65537);
	expect_utc_fallback(p);

	/* Truncated headers (< 44 B) */
	write_file_bytes(p, buf, 43);
	expect_utc_fallback(p);
	write_file_bytes(p, buf, 0);
	expect_utc_fallback(p);

	/* Valid v2 baseline for targeted corruptions */
	struct tz_tt_spec tt2[] = { { 3600, 0, "OK1" }, { 7200, 1, "OK2" } };
	int64_t t2[] = { 1000000, 2000000 };
	uint8_t idx2[] = { 0, 1 };
	struct tz_build_spec s2 = { '2', 2, t2, idx2, 2, tt2, "<OK1>-1<OK2>-2,M3.2.0,M11.1.0" };
	size_t n2 = build_tzif_bytes(buf, sizeof buf, &s2);
	write_file_bytes(p, buf, n2);
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	expect_zone_at(1500000, 3600, 0, "OK1");

	/* Bad magic */
	memcpy(bad, buf, n2);
	bad[3] = 'X';
	write_file_bytes(p, bad, n2);
	expect_utc_fallback(p);

	/* Unknown version '5', the same in both headers */
	s2.version = '5';
	size_t n5 = build_tzif_bytes(bad, sizeof bad, &s2);
	write_file_bytes(p, bad, n5);
	expect_utc_fallback(p);

	/* Truncated v2 section */
	write_file_bytes(p, buf, n2 - 30);
	expect_utc_fallback(p);

	/* Overflowing header counts */
	memcpy(bad, buf, n2);
	put_be32(bad + 32, 0x40000000U);
	write_file_bytes(p, bad, n2);
	expect_utc_fallback(p);

	/* Zero typecnt */
	memcpy(bad, buf, n2);
	put_be32(bad + 36, 0);
	write_file_bytes(p, bad, n2);
	expect_utc_fallback(p);

	/* Invalid isstdcnt != 0 && != typecnt */
	memcpy(bad, buf, n2);
	put_be32(bad + 24, 1);
	write_file_bytes(p, bad, n2);
	expect_utc_fallback(p);

	/* Unsorted transitions */
	int64_t t_unsorted[] = { 2000000, 2000000 };
	struct tz_build_spec s_unsorted = { '2', 2, t_unsorted, idx2, 2, tt2, "" };
	size_t nu = build_tzif_bytes(bad, sizeof bad, &s_unsorted);
	write_file_bytes(p, bad, nu);
	expect_utc_fallback(p);

	/* Out-of-range transition type index */
	uint8_t idx_oob[] = { 0, 2 };
	struct tz_build_spec s_oob = { '2', 2, t2, idx_oob, 2, tt2, "" };
	size_t no = build_tzif_bytes(bad, sizeof bad, &s_oob);
	write_file_bytes(p, bad, no);
	expect_utc_fallback(p);

	/* Invalid isdst == 2 */
	struct tz_tt_spec tt_bad_dst[] = { { 3600, 2, "BAD" } };
	struct tz_build_spec s_bdst = { '2', 0, NULL, NULL, 1, tt_bad_dst, "" };
	size_t nbd = build_tzif_bytes(bad, sizeof bad, &s_bdst);
	write_file_bytes(p, bad, nbd);
	expect_utc_fallback(p);

	/* Non-NUL-terminated abbrevs */
	struct tz_tt_spec tt_ok = { 3600, 0, "NONUL" };
	struct tz_build_spec s_nn = { '\0', 0, NULL, NULL, 1, &tt_ok, NULL };
	size_t nnn = build_tzif_bytes(bad, sizeof bad, &s_nn);
	bad[nnn - 1] = 'X';
	write_file_bytes(p, bad, nnn);
	expect_utc_fallback(p);

	/* Out-of-range abbrind */
	size_t nai = build_tzif_bytes(bad, sizeof bad, &s_nn);
	bad[44 + 5] = 200;
	write_file_bytes(p, bad, nai);
	expect_utc_fallback(p);

	/* Missing footer on v2 */
	struct tz_build_spec s_nofoot = { '2', 0, NULL, NULL, 1, &tt_ok, NULL };
	size_t nnf = build_tzif_bytes(bad, sizeof bad, &s_nofoot);
	write_file_bytes(p, bad, nnf);
	expect_utc_fallback(p);

	/* Single-newline footer on v2 (invalid) */
	bad[nnf] = '\n';
	write_file_bytes(p, bad, nnf + 1);
	expect_utc_fallback(p);

	/* Interior newline and interior NUL in v2 footer */
	struct tz_build_spec s_ifoot = { '2', 0, NULL, NULL, 1, &tt_ok, "EST5\nEDT" };
	size_t nif = build_tzif_bytes(bad, sizeof bad, &s_ifoot);
	write_file_bytes(p, bad, nif);
	expect_utc_fallback(p);
	bad[nif - 5] = '\0';
	write_file_bytes(p, bad, nif);
	expect_utc_fallback(p);

	/* Invalid POSIX footer syntax */
	struct tz_build_spec s_badfoot = { '2', 0, NULL, NULL, 1, &tt_ok, "EST5EDT,M13.1.0,M11.1.0" };
	size_t nbf = build_tzif_bytes(bad, sizeof bad, &s_badfoot);
	write_file_bytes(p, bad, nbf);
	expect_utc_fallback(p);

	/* Valid empty "\n\n" footer on v2 */
	struct tz_build_spec s_empty = { '2', 0, NULL, NULL, 1, &tt_ok, "" };
	size_t nem = build_tzif_bytes(bad, sizeof bad, &s_empty);
	write_file_bytes(p, bad, nem);
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	expect_zone_at(1705276800, 3600, 0, "NONUL");
}

static void test_malformed_posix_tz(void)
{
	static const char *const bad_rules[] = {
		"AB5",
		"<AB>5",
		"<ABC5",
		"<A!B>5",
		"EST+",
		"EST5:",
		"EST5:30:",
		"EST5:60",
		"EST5:00:60",
		"EST999999999999",
		"UTC+25:00:00",
		"UTC-26:00:00",
		"MAX-25:59:59DST",
		"EST5EDT,M3.2.0",
		"EST5EDT,M0.1.0,M11.1.0",
		"EST5EDT,M13.1.0,M11.1.0",
		"EST5EDT,M3.6.0,M11.1.0",
		"EST5EDT,M3.2.7,M11.1.0",
		"EST5EDT,J0,J365",
		"EST5EDT,J366,J100",
		"EST5EDT,366,100",
		"EST5EDT,M3.2.0/168,M11.1.0",
		"EST5EDT,M3.2.0/-168,M11.1.0",
		"EST5EDT,M3.2.0/+-1,M11.1.0",
		"EST5EDT,M3.2.0,M11.1.0trailing",
		"EST5,M3.2.0,M11.1.0",
	};
	for (size_t i = 0; i < sizeof bad_rules / sizeof bad_rules[0]; i++) {
		expect_utc_fallback(bad_rules[i]);
	}
}

static void test_offset_extremes_and_wide_mktime(void)
{
	const char *p = "/tmp/extremes.tzif";
	unsigned char buf[4096];

	/* Reject INT32_MIN, -90000, +93600 in TZif */
	int32_t bad_offs[] = { INT32_MIN, -90000, 93600 };
	for (size_t i = 0; i < 3; i++) {
		struct tz_tt_spec tt = { bad_offs[i], 0, "BAD" };
		struct tz_build_spec sp = { '2', 0, NULL, NULL, 1, &tt, "" };
		size_t n = build_tzif_bytes(buf, sizeof buf, &sp);
		write_file_bytes(p, buf, n);
		expect_utc_fallback(p);
	}

	/* Accept exact RFC 9636 extremes -89999 and +93599 and test wide opposite-DST mktime */
	int64_t trans[] = { 1700000000 };
	uint8_t idxs[] = { 1 };
	struct tz_tt_spec tt[] = {
		{ -89999, 0, "MINO" },
		{ 93599, 1, "MAXO" },
	};
	struct tz_build_spec sp = { '2', 1, trans, idxs, 2, tt, "" };
	size_t n = build_tzif_bytes(buf, sizeof buf, &sp);
	write_file_bytes(p, buf, n);
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();

	expect_zone_at(1699999999, -89999, 0, "MINO");
	expect_zone_at(1700000000, 93599, 1, "MAXO");

	/* Explicit opposite-DST mktime across the 183,598s delta */
	struct tm tm;
	time_t base = 1699950000;
	TZ_CHECK(localtime_r(&base, &tm) == &tm);
	TZ_CHECK(tm.tm_isdst == 0 && tm.tm_gmtoff == -89999);
	tm.tm_isdst = 1; /* Request opposite DST (+93599): shifts epoch by -(93599 - (-89999)) = -183598 */
	time_t shifted = mktime(&tm);
	TZ_CHECK(shifted == base - 183598);
	TZ_CHECK(tm.tm_gmtoff == -89999 && tm.tm_isdst == 0);

	/* POSIX TZ extremes -89999 (+24:59:59) and +93599 (-25:59:59) */
	TZ_CHECK(setenv("TZ", "MIN+24:59:59", 1) == 0);
	tzset();
	expect_zone_at(1705276800, -89999, 0, "MIN");
	TZ_CHECK(setenv("TZ", "MAX-25:59:59", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 93599, 0, "MAX");
}

static void test_type0_zero_one_trans_and_rothera(void)
{
	const char *p = "/tmp/type0.tzif";
	unsigned char buf[4096];

	/* 1. types[0] marked isdst = 1, 1 transition with empty "\n\n" footer */
	int64_t t_one[] = { 1000000 };
	uint8_t idx_one[] = { 1 };
	struct tz_tt_spec tt_dst0[] = {
		{ 3600, 1, "DST0" },
		{ 0, 0, "STD1" },
	};
	struct tz_build_spec sp_dst0 = { '2', 1, t_one, idx_one, 2, tt_dst0, "" };
	size_t n = build_tzif_bytes(buf, sizeof buf, &sp_dst0);
	write_file_bytes(p, buf, n);
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	expect_zone_at(999999, 3600, 1, "DST0");
	expect_zone_at(1000000, 0, 0, "STD1");

	struct tm tm;
	time_t e_pre = 999999;
	TZ_CHECK(localtime_r(&e_pre, &tm) == &tm);
	TZ_CHECK(mktime(&tm) == e_pre);
	TZ_CHECK(tm.tm_isdst == 1 && tm.tm_gmtoff == 3600 && strcmp(tm.tm_zone, "DST0") == 0);

	time_t e_post = 1003600;
	TZ_CHECK(localtime_r(&e_post, &tm) == &tm);
	TZ_CHECK(mktime(&tm) == e_post);
	TZ_CHECK(tm.tm_isdst == 0 && tm.tm_gmtoff == 0 && strcmp(tm.tm_zone, "STD1") == 0);

	/* 2. 0-transition TZif with nonempty changing DST footer (including pre-1970 year!) */
	struct tz_tt_spec tt_zero = { -18000, 0, "EST" };
	struct tz_build_spec sp_zero = { '2', 0, NULL, NULL, 1, &tt_zero, "EST5EDT,M3.2.0,M11.1.0" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_zero);
	write_file_bytes(p, buf, n);
	tzset();
	expect_zone_at(1705276800, -18000, 0, "EST"); /* 2024-01-15 */
	expect_zone_at(1721001600, -14400, 1, "EDT"); /* 2024-07-15 */
	expect_zone_at(-30000000, -18000, 0, "EST");  /* 1969-01-18 */
	expect_zone_at(-15000000, -14400, 1, "EDT");  /* 1969-07-11 */

	/* 3. Antarctica/Rothera shape (1-transition v2 with footer <-03>3) */
	int64_t t_roth[] = { 218246400 }; /* 1976-12-01 00:00:00 UTC */
	uint8_t idx_roth[] = { 1 };
	struct tz_tt_spec tt_roth[] = {
		{ 0, 0, "-00" },
		{ -10800, 0, "-03" },
	};
	struct tz_build_spec sp_roth = { '2', 1, t_roth, idx_roth, 2, tt_roth, "<-03>3" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_roth);
	write_file_bytes(p, buf, n);
	tzset();
	expect_zone_at(218246399, 0, 0, "-00");
	expect_zone_at(218246400, -10800, 0, "-03");

	time_t r_pre = 218246399;
	TZ_CHECK(localtime_r(&r_pre, &tm) == &tm);
	TZ_CHECK(mktime(&tm) == r_pre);
	TZ_CHECK(tm.tm_gmtoff == 0 && tm.tm_isdst == 0 && strcmp(tm.tm_zone, "-00") == 0);

	time_t r_post = 218257200; /* 1976-12-01 00:00:00 -03 */
	TZ_CHECK(localtime_r(&r_post, &tm) == &tm);
	TZ_CHECK(mktime(&tm) == r_post);
	TZ_CHECK(tm.tm_gmtoff == -10800 && tm.tm_isdst == 0 && strcmp(tm.tm_zone, "-03") == 0);
}

static void test_legal_dst_and_dispatch(void)
{
	unsigned char buf[4096];

	/* Synthetic v3 Asia/Hebron (2053 4-transition year + 2087 /50 footer) */
	int64_t t_heb[] = { 2626819200LL, 2628025200LL, 2632262400LL, 2644959600LL, 3686425200LL };
	uint8_t idx_heb[] = { 1, 0, 1, 0, 0 };
	struct tz_tt_spec tt_heb[] = {
		{ 7200, 0, "EET" },
		{ 10800, 1, "EEST" },
	};
	struct tz_build_spec sp_heb = { '3', 5, t_heb, idx_heb, 2, tt_heb, "EET-2EEST,M3.4.4/50,M10.4.4/50" };
	size_t n = build_tzif_bytes(buf, sizeof buf, &sp_heb);
	write_file_bytes("/usr/share/zoneinfo/Asia/Hebron", buf, n);
	TZ_CHECK(setenv("TZ", "Asia/Hebron", 1) == 0);
	tzset();
	expect_zone_at(2626819199LL, 7200, 0, "EET");
	expect_zone_at(2626819200LL, 10800, 1, "EEST");
	expect_zone_at(2628025200LL, 7200, 0, "EET");
	expect_zone_at(2632262400LL, 10800, 1, "EEST");
	expect_zone_at(2644959600LL, 7200, 0, "EET");
	/* 2087 v3 /50 footer: March 2087 4th Thu is Mar 27; +50h = Mar 29 02:00 EET (00:00 UTC = 3699734400) */
	expect_zone_at(3699734399LL, 7200, 0, "EET");
	expect_zone_at(3699734400LL, 10800, 1, "EEST");

	/* Europe/Dublin negative DST (IST isdst=0, GMT isdst=1) */
	struct tz_tt_spec tt_dub = { 3600, 0, "IST" };
	struct tz_build_spec sp_dub = { '2', 0, NULL, NULL, 1, &tt_dub, "IST-1GMT0,M10.5.0,M3.5.0/1" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_dub);
	write_file_bytes("/usr/share/zoneinfo/Europe/Dublin", buf, n);
	TZ_CHECK(setenv("TZ", "Europe/Dublin", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 0, 1, "GMT");
	expect_zone_at(1721001600, 3600, 0, "IST");

	/* Africa/Casablanca 2018-10-28 same-offset +01 DST -> +01 STD */
	int64_t t_cas[] = { 1540692000LL };
	uint8_t idx_cas[] = { 1 };
	struct tz_tt_spec tt_cas[] = { { 3600, 1, "+01" }, { 3600, 0, "+01" } };
	struct tz_build_spec sp_cas = { '2', 1, t_cas, idx_cas, 2, tt_cas, "" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_cas);
	write_file_bytes("/usr/share/zoneinfo/Africa/Casablanca", buf, n);
	TZ_CHECK(setenv("TZ", "Africa/Casablanca", 1) == 0);
	tzset();
	expect_zone_at(1540691999LL, 3600, 1, "+01");
	expect_zone_at(1540692000LL, 3600, 0, "+01");

	/* Europe/London 1968-10-26 + wartime BDST */
	int64_t t_lon[] = { -898041600LL, -37242000LL };
	uint8_t idx_lon[] = { 1, 2 };
	struct tz_tt_spec tt_lon[] = {
		{ 3600, 1, "BST" },
		{ 7200, 1, "BDST" },
		{ 3600, 0, "BST" },
	};
	struct tz_build_spec sp_lon = { '2', 2, t_lon, idx_lon, 3, tt_lon, "" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_lon);
	write_file_bytes("/usr/share/zoneinfo/Europe/London", buf, n);
	TZ_CHECK(setenv("TZ", "Europe/London", 1) == 0);
	tzset();
	expect_zone_at(-898041600LL, 7200, 1, "BDST");
	expect_zone_at(-37242001LL, 7200, 1, "BDST");
	expect_zone_at(-37242000LL, 3600, 0, "BST");

	/* Australia/Lord_Howe, Antarctica/Troll, Pacific/Chatham */
	struct tz_tt_spec tt_lh = { 37800, 0, "+1030" };
	struct tz_build_spec sp_lh = { '2', 0, NULL, NULL, 1, &tt_lh, "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_lh);
	write_file_bytes("/usr/share/zoneinfo/Australia/Lord_Howe", buf, n);
	TZ_CHECK(setenv("TZ", "Australia/Lord_Howe", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 39600, 1, "+11");
	expect_zone_at(1721001600, 37800, 0, "+1030");

	struct tz_tt_spec tt_tr = { 0, 0, "+00" };
	struct tz_build_spec sp_tr = { '2', 0, NULL, NULL, 1, &tt_tr, "<+00>0<+02>-2,M3.5.0/1,M10.5.0/3" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_tr);
	write_file_bytes("/usr/share/zoneinfo/Antarctica/Troll", buf, n);
	TZ_CHECK(setenv("TZ", "Antarctica/Troll", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 0, 0, "+00");
	expect_zone_at(1721001600, 7200, 1, "+02");

	struct tz_tt_spec tt_ch = { 45900, 0, "+1245" };
	struct tz_build_spec sp_ch = { '2', 0, NULL, NULL, 1, &tt_ch, "<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_ch);
	write_file_bytes("/usr/share/zoneinfo/Pacific/Chatham", buf, n);
	TZ_CHECK(setenv("TZ", "Pacific/Chatham", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 49500, 1, "+1345");
	expect_zone_at(1721001600, 45900, 0, "+1245");

	/* TZ dispatch matrix */
	write_simple_tzif("/etc/localtime", 32400, 0, "JST", "JST-9");
	write_simple_tzif("/usr/share/zoneinfo/America/New_York", -18000, 0, "EST", "EST5EDT,M3.2.0,M11.1.0");
	write_simple_tzif("/usr/share/zoneinfo/EST5EDT", -18000, 0, "EST", "EST5EDT,M3.2.0,M11.1.0");
	write_simple_tzif("/tmp/custom.tzif", 19800, 0, "CUST", "CUST-5:30");
	write_simple_tzif("./rel.tzif", -12600, 0, "RELT", "RELT3:30");

	/* Unset TZ -> /etc/localtime */
	TZ_CHECK(unsetenv("TZ") == 0);
	tzset();
	expect_zone_at(1705276800, 32400, 0, "JST");

	/* TZ="" -> UTC */
	expect_utc_fallback("");

	/* Lone TZ=":" -> UTC (NOT /etc/localtime!) */
	expect_utc_fallback(":");

	/* TZ=":America/New_York" -> zoneinfo */
	TZ_CHECK(setenv("TZ", ":America/New_York", 1) == 0);
	tzset();
	expect_zone_at(1705276800, -18000, 0, "EST");
	expect_zone_at(1721001600, -14400, 1, "EDT");

	/* TZ="EST5EDT" (POSIX rule, no dates) vs TZ=":EST5EDT" (zoneinfo file) */
	TZ_CHECK(setenv("TZ", "EST5EDT", 1) == 0);
	tzset();
	TZ_CHECK(daylight == 1 && timezone == 18000);
	expect_zone_at(1705276800, -18000, 0, "EST");
	expect_zone_at(1721001600, -18000, 0, "EST");

	TZ_CHECK(setenv("TZ", ":EST5EDT", 1) == 0);
	tzset();
	expect_zone_at(1705276800, -18000, 0, "EST");
	expect_zone_at(1721001600, -14400, 1, "EDT");

	/* TZ="UTC" and TZ="GMT" */
	TZ_CHECK(setenv("TZ", "UTC", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 0, 0, "UTC");

	TZ_CHECK(setenv("TZ", "GMT", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 0, 0, "GMT");

	/* Explicit absolute & relative paths */
	TZ_CHECK(setenv("TZ", "/tmp/custom.tzif", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 19800, 0, "CUST");

	TZ_CHECK(setenv("TZ", "./rel.tzif", 1) == 0);
	tzset();
	expect_zone_at(1705276800, -12600, 0, "RELT");

	/* Invalid/Zone -> UTC */
	expect_utc_fallback("Invalid/Zone");
}

static void expect_roundtrip_line(int line, time_t epoch, int year, int mon, int mday,
                                  int hour, int min, int sec, int want_off, int want_dst,
                                  const char *want_name, int allow_fold_auto)
{
	struct tm tm;
	int saved = EPROTO;
	errno = saved;
	if (localtime_r(&epoch, &tm) != &tm || errno != saved) {
		fprintf(stderr, "FAIL line %d: localtime_r failed (errno=%d)\n", line, errno);
		abort();
	}
	if (tm.tm_year != year - 1900 || tm.tm_mon != mon - 1 || tm.tm_mday != mday ||
	    tm.tm_hour != hour || tm.tm_min != min || tm.tm_sec != sec ||
	    tm.tm_gmtoff != want_off || tm.tm_isdst != want_dst ||
	    !tm.tm_zone || strcmp(tm.tm_zone, want_name) != 0) {
		fprintf(stderr,
		        "FAIL line %d: localtime_r(%lld) got %04d-%02d-%02d %02d:%02d:%02d off=%d dst=%d zone='%s'\n",
		        line, (long long)epoch, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
		        tm.tm_hour, tm.tm_min, tm.tm_sec, tm.tm_gmtoff, tm.tm_isdst,
		        tm.tm_zone ? tm.tm_zone : "(null)");
		abort();
	}

	/* Round-trip through mktime with explicit tm_isdst */
	struct tm mk1 = tm;
	time_t r1 = mktime(&mk1);
	if (r1 != epoch || mk1.tm_year != tm.tm_year || mk1.tm_mon != tm.tm_mon ||
	    mk1.tm_mday != tm.tm_mday || mk1.tm_hour != tm.tm_hour || mk1.tm_min != tm.tm_min ||
	    mk1.tm_sec != tm.tm_sec || mk1.tm_gmtoff != want_off || mk1.tm_isdst != want_dst ||
	    !mk1.tm_zone || strcmp(mk1.tm_zone, want_name) != 0) {
		fprintf(stderr, "FAIL line %d: mktime(explicit) got %lld want %lld\n",
		        line, (long long)r1, (long long)epoch);
		abort();
	}

	/* Also verify mktime with tm_isdst = -1 on unambiguous instants */
	if (allow_fold_auto) return;
	struct tm mk2 = tm;
	mk2.tm_isdst = -1;
	time_t r2 = mktime(&mk2);
	if (r2 != epoch || mk2.tm_year != tm.tm_year || mk2.tm_mon != tm.tm_mon ||
	    mk2.tm_mday != tm.tm_mday || mk2.tm_hour != tm.tm_hour || mk2.tm_min != tm.tm_min ||
	    mk2.tm_sec != tm.tm_sec || mk2.tm_gmtoff != want_off || mk2.tm_isdst != want_dst ||
	    !mk2.tm_zone || strcmp(mk2.tm_zone, want_name) != 0) {
		fprintf(stderr, "FAIL line %d: mktime(-1) got %lld want %lld\n",
		        line, (long long)r2, (long long)epoch);
		abort();
	}
}

#define expect_roundtrip(e, y, mo, d, h, mi, s, off, dst, name) \
	expect_roundtrip_line(__LINE__, (e), (y), (mo), (d), (h), (mi), (s), (off), (dst), (name), 0)
#define expect_roundtrip_fold(e, y, mo, d, h, mi, s, off, dst, name) \
	expect_roundtrip_line(__LINE__, (e), (y), (mo), (d), (h), (mi), (s), (off), (dst), (name), 1)

static void check_all_year_dst_rule(void)
{
	expect_roundtrip(1704067199, 2023, 12, 31, 19, 59, 59, -14400, 1, "EDT");
	expect_roundtrip(1704067200, 2023, 12, 31, 20, 0, 0, -14400, 1, "EDT");
	expect_roundtrip(1704077999, 2023, 12, 31, 22, 59, 59, -14400, 1, "EDT");
	expect_roundtrip(1704078000, 2023, 12, 31, 23, 0, 0, -14400, 1, "EDT");
	expect_roundtrip(1704081599, 2023, 12, 31, 23, 59, 59, -14400, 1, "EDT");
	expect_roundtrip(1704081600, 2024, 1, 1, 0, 0, 0, -14400, 1, "EDT");
}

static void test_year_boundary_dst_rules(void)
{
	unsigned char buf[4096];
	const char *p = "/tmp/yb_rule.tzif";

	/* 1a. RFC 9636 §3.3.1 permanent-DST direct POSIX TZ */
	TZ_CHECK(setenv("TZ", "XXX3EDT4,0/0,J365/23", 1) == 0);
	tzset();
	check_all_year_dst_rule();

	/* 1b. RFC 9636 §3.3.1 permanent-DST zero-transition v2 footer */
	struct tz_tt_spec tt_perm = { -10800, 0, "XXX" };
	struct tz_build_spec sp_v2 = { '2', 0, NULL, NULL, 1, &tt_perm, "XXX3EDT4,0/0,J365/23" };
	size_t n = build_tzif_bytes(buf, sizeof buf, &sp_v2);
	write_file_bytes(p, buf, n);
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	check_all_year_dst_rule();

	/* 1c. RFC 9636 Appendix A permanent-DST zero-transition v3 footer (EST5EDT,0/0,J365/25) */
	struct tz_tt_spec tt_est = { -18000, 0, "EST" };
	struct tz_build_spec sp_v3p = { '3', 0, NULL, NULL, 1, &tt_est, "EST5EDT,0/0,J365/25" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_v3p);
	write_file_bytes(p, buf, n);
	tzset();
	check_all_year_dst_rule();

	/* 2. Jan 1 local transition falling in Dec UTC (STD-2DST,J1/0,J182/0) */
	TZ_CHECK(setenv("TZ", "STD-2DST,J1/0,J182/0", 1) == 0);
	tzset();
	expect_roundtrip(1704059999, 2023, 12, 31, 23, 59, 59, 7200, 0, "STD");
	expect_roundtrip(1704060000, 2024, 1, 1, 1, 0, 0, 10800, 1, "DST");
	expect_roundtrip(1704063600, 2024, 1, 1, 2, 0, 0, 10800, 1, "DST");
	expect_roundtrip(1704067200, 2024, 1, 1, 3, 0, 0, 10800, 1, "DST");
	expect_roundtrip_fold(1719781199, 2024, 6, 30, 23, 59, 59, 10800, 1, "DST");
	expect_roundtrip_fold(1719781200, 2024, 6, 30, 23, 0, 0, 7200, 0, "STD");
	expect_roundtrip(1719784800, 2024, 7, 1, 0, 0, 0, 7200, 0, "STD");

	/* 3. Southern hemisphere crossing Dec 31 / Jan 1 */
	TZ_CHECK(setenv("TZ", "AEST-10AEDT,M10.1.0,M4.1.0/3", 1) == 0);
	tzset();
	expect_roundtrip(1704067199, 2024, 1, 1, 10, 59, 59, 39600, 1, "AEDT");
	expect_roundtrip(1704067200, 2024, 1, 1, 11, 0, 0, 39600, 1, "AEDT");
	expect_roundtrip_fold(1712419199, 2024, 4, 7, 2, 59, 59, 39600, 1, "AEDT");
	expect_roundtrip_fold(1712419200, 2024, 4, 7, 2, 0, 0, 36000, 0, "AEST");
	expect_roundtrip(1712422800, 2024, 4, 7, 3, 0, 0, 36000, 0, "AEST");
	expect_roundtrip(1728143999, 2024, 10, 6, 1, 59, 59, 36000, 0, "AEST");
	expect_roundtrip(1728144000, 2024, 10, 6, 3, 0, 0, 39600, 1, "AEDT");

	/* 4a. Extended v3 negative hour transition (<-02>2<-01>,M3.5.0/-1,M10.5.0/0) */
	struct tz_tt_spec tt_nuuk = { -7200, 0, "-02" };
	struct tz_build_spec sp_nuuk = { '3', 0, NULL, NULL, 1, &tt_nuuk, "<-02>2<-01>,M3.5.0/-1,M10.5.0/0" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_nuuk);
	write_file_bytes(p, buf, n);
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	expect_roundtrip(1711846799, 2024, 3, 30, 22, 59, 59, -7200, 0, "-02");
	expect_roundtrip(1711846800, 2024, 3, 31, 0, 0, 0, -3600, 1, "-01");
	expect_roundtrip_fold(1729990799, 2024, 10, 26, 23, 59, 59, -3600, 1, "-01");
	expect_roundtrip_fold(1729990800, 2024, 10, 26, 23, 0, 0, -7200, 0, "-02");
	expect_roundtrip(1729994400, 2024, 10, 27, 0, 0, 0, -7200, 0, "-02");

	/* 4b. Extended v3 >24h transition (EET-2EEST,M3.4.4/50,M10.4.4/50) */
	struct tz_tt_spec tt_eet = { 7200, 0, "EET" };
	struct tz_build_spec sp_eet = { '3', 0, NULL, NULL, 1, &tt_eet, "EET-2EEST,M3.4.4/50,M10.4.4/50" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_eet);
	write_file_bytes(p, buf, n);
	tzset();
	expect_roundtrip(1711756799, 2024, 3, 30, 1, 59, 59, 7200, 0, "EET");
	expect_roundtrip(1711756800, 2024, 3, 30, 3, 0, 0, 10800, 1, "EEST");
	expect_roundtrip_fold(1729897199, 2024, 10, 26, 1, 59, 59, 10800, 1, "EEST");
	expect_roundtrip_fold(1729897200, 2024, 10, 26, 1, 0, 0, 7200, 0, "EET");
	expect_roundtrip(1729900800, 2024, 10, 26, 2, 0, 0, 7200, 0, "EET");

	/* 4c. Year-crossing extended v3 negative hour (STD0DST-1,J1/-24,J182/0) */
	struct tz_tt_spec tt_neg = { 0, 0, "STD" };
	struct tz_build_spec sp_neg = { '3', 0, NULL, NULL, 1, &tt_neg, "STD0DST-1,J1/-24,J182/0" };
	n = build_tzif_bytes(buf, sizeof buf, &sp_neg);
	write_file_bytes(p, buf, n);
	tzset();
	expect_roundtrip(1703980799, 2023, 12, 30, 23, 59, 59, 0, 0, "STD");
	expect_roundtrip(1703980800, 2023, 12, 31, 1, 0, 0, 3600, 1, "DST");
}

/* POSIX allows a sign and up to 167 hours in the rule times of TZ itself. */
static void test_extended_hours_in_env(void)
{
	/* Israel: Friday 02:00 as Thursday + 26h */
	TZ_CHECK(setenv("TZ", "IST-2IDT,M3.4.4/26,M10.5.0", 1) == 0);
	tzset();
	expect_roundtrip(1711670399, 2024, 3, 29, 1, 59, 59, 7200, 0, "IST");
	expect_roundtrip(1711670400, 2024, 3, 29, 3, 0, 0, 10800, 1, "IDT");

	/* Nuuk: Saturday 23:00 as Sunday - 1h */
	TZ_CHECK(setenv("TZ", "<-02>2<-01>,M3.5.0/-1,M10.5.0/0", 1) == 0);
	tzset();
	expect_roundtrip(1711846799, 2024, 3, 30, 22, 59, 59, -7200, 0, "-02");
	expect_roundtrip(1711846800, 2024, 3, 31, 0, 0, 0, -3600, 1, "-01");

	TZ_CHECK(setenv("TZ", "EST5EDT,M3.2.0/+2,M11.1.0/+2", 1) == 0);
	tzset();
	expect_roundtrip(1710053999, 2024, 3, 10, 1, 59, 59, -18000, 0, "EST");
	expect_roundtrip(1710054000, 2024, 3, 10, 3, 0, 0, -14400, 1, "EDT");

	/* The largest hours: 2024-03-10 + 167h, 2024-11-03 - 167h */
	TZ_CHECK(setenv("TZ", "EST5EDT,M3.2.0/167,M11.1.0/-167", 1) == 0);
	tzset();
	expect_roundtrip(1710647999, 2024, 3, 16, 22, 59, 59, -18000, 0, "EST");
	expect_roundtrip(1710648000, 2024, 3, 17, 0, 0, 0, -14400, 1, "EDT");
	expect_zone_at(1730005199, -14400, 1, "EDT");
	expect_zone_at(1730005200, -18000, 0, "EST");
}

/* RFC 9636 version 4 is version 3 with other rules for leap seconds. */
static void test_v4_file(void)
{
	const char *p = "/tmp/v4.tzif";
	unsigned char buf[4096];
	struct tz_tt_spec tt = { -7200, 0, "-02" };
	struct tz_build_spec sp = { '4', 0, NULL, NULL, 1, &tt, "<-02>2<-01>,M3.5.0/-1,M10.5.0/0" };
	size_t n = build_tzif_bytes(buf, sizeof buf, &sp);
	write_file_bytes(p, buf, n);
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	expect_zone_at(1711846799, -7200, 0, "-02");
	expect_zone_at(1711846800, -3600, 1, "-01");
}

static void test_repeated_hour_and_positive_isdst(void)
{
	unsigned char buf[4096];
	const char *p = "/tmp/iqaluit.tzif";

	/* 1. America/Iqaluit 1999-10-31 repeated midnight:
	 * type 0 = EST -18000 (isdst=0), trans 923209200 -> EDT -14400 (isdst=1),
	 * trans 941349600 -> CST -21600 (isdst=0), empty footer. */
	int64_t t_iq[] = { 923209200LL, 941349600LL };
	uint8_t idx_iq[] = { 1, 2 };
	struct tz_tt_spec tt_iq[] = {
		{ -18000, 0, "EST" },
		{ -14400, 1, "EDT" },
		{ -21600, 0, "CST" },
	};
	struct tz_build_spec sp_iq = { '2', 2, t_iq, idx_iq, 3, tt_iq, "" };
	size_t n = build_tzif_bytes(buf, sizeof buf, &sp_iq);
	write_file_bytes(p, buf, n);
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();

	/* Both 1999-10-31 00:00:00 midnights round-trip cleanly with explicit tm_isdst */
	expect_roundtrip_fold(941342400, 1999, 10, 31, 0, 0, 0, -14400, 1, "EDT");
	expect_roundtrip_fold(941349600, 1999, 10, 31, 0, 0, 0, -21600, 0, "CST");
	expect_roundtrip_fold(941356799, 1999, 10, 31, 1, 59, 59, -21600, 0, "CST");
	expect_roundtrip(941356800, 1999, 10, 31, 2, 0, 0, -21600, 0, "CST");

	/* 2. Positive tm_isdst > 0 (e.g., 2) must behave identically to tm_isdst == 1 */
	TZ_CHECK(setenv("TZ", ":America/New_York", 1) == 0);
	tzset();

	time_t jul = 1721001600;
	struct tm tm_jul;
	TZ_CHECK(localtime_r(&jul, &tm_jul) == &tm_jul);
	TZ_CHECK(tm_jul.tm_isdst == 1 && tm_jul.tm_gmtoff == -14400 && strcmp(tm_jul.tm_zone, "EDT") == 0);

	struct tm mk_one = tm_jul;
	mk_one.tm_isdst = 1;
	struct tm mk_two = tm_jul;
	mk_two.tm_isdst = 2;
	TZ_CHECK(mktime(&mk_one) == jul);
	TZ_CHECK(mktime(&mk_two) == jul);
	TZ_CHECK(mk_two.tm_isdst == 1 && mk_two.tm_gmtoff == -14400 && strcmp(mk_two.tm_zone, "EDT") == 0);
	TZ_CHECK(mk_two.tm_hour == mk_one.tm_hour && mk_two.tm_mday == mk_one.tm_mday);

	/* On a non-DST instant (Jan), tm_isdst = 1 and tm_isdst = 2 must shift identically */
	time_t jan = 1705276800;
	struct tm tm_jan;
	TZ_CHECK(localtime_r(&jan, &tm_jan) == &tm_jan);
	TZ_CHECK(tm_jan.tm_isdst == 0 && tm_jan.tm_gmtoff == -18000 && strcmp(tm_jan.tm_zone, "EST") == 0);

	struct tm mk_j0 = tm_jan, mk_j1 = tm_jan, mk_j2 = tm_jan;
	mk_j0.tm_isdst = 0;
	mk_j1.tm_isdst = 1;
	mk_j2.tm_isdst = 2;
	TZ_CHECK(mktime(&mk_j0) == jan);
	time_t r_j1 = mktime(&mk_j1);
	time_t r_j2 = mktime(&mk_j2);
	TZ_CHECK(r_j1 == jan - 3600 && r_j2 == r_j1);
	TZ_CHECK(mk_j2.tm_isdst == 0 && mk_j2.tm_gmtoff == -18000 && mk_j2.tm_hour == mk_j1.tm_hour);
}

static void test_host_zoneinfo_if_present(void)
{
	/* Cross-check real host TZif files when present; accommodate both IANA main
	 * and Debian/Ubuntu rearguard tzdata builds (exact main-format negative DST
	 * and Ramadan rules are tested deterministically in test_legal_dst_and_dispatch). */
	if (access("/host-zoneinfo/Antarctica/Rothera", R_OK) != 0) return;

	TZ_CHECK(setenv("TZ", "/host-zoneinfo/Antarctica/Rothera", 1) == 0);
	tzset();
	expect_zone_at(218246399, 0, 0, "-00");
	expect_zone_at(218246400, -10800, 0, "-03");

	TZ_CHECK(setenv("TZ", "/host-zoneinfo/Europe/Dublin", 1) == 0);
	tzset();
	time_t jan = 1705276800, jul = 1721001600;
	struct tm tm_jan, tm_jul;
	TZ_CHECK(localtime_r(&jan, &tm_jan) == &tm_jan);
	TZ_CHECK(localtime_r(&jul, &tm_jul) == &tm_jul);
	TZ_CHECK(tm_jan.tm_gmtoff == 0 && strcmp(tm_jan.tm_zone, "GMT") == 0);
	TZ_CHECK(tm_jul.tm_gmtoff == 3600 && strcmp(tm_jul.tm_zone, "IST") == 0);
	TZ_CHECK(tm_jan.tm_isdst != tm_jul.tm_isdst);

	TZ_CHECK(setenv("TZ", "/host-zoneinfo/Africa/Casablanca", 1) == 0);
	tzset();
	time_t cas_pre = 1540691999, cas_post = 1540692000;
	struct tm tm_cp1, tm_cp2;
	TZ_CHECK(localtime_r(&cas_pre, &tm_cp1) == &tm_cp1);
	TZ_CHECK(localtime_r(&cas_post, &tm_cp2) == &tm_cp2);
	TZ_CHECK(tm_cp1.tm_gmtoff == 3600 && strcmp(tm_cp1.tm_zone, "+01") == 0);
	TZ_CHECK(tm_cp2.tm_gmtoff == 3600 && strcmp(tm_cp2.tm_zone, "+01") == 0);

	TZ_CHECK(setenv("TZ", "/host-zoneinfo/Europe/London", 1) == 0);
	tzset();
	time_t lon68 = -37242000;
	struct tm tm_lon68;
	TZ_CHECK(localtime_r(&lon68, &tm_lon68) == &tm_lon68);
	TZ_CHECK(tm_lon68.tm_gmtoff == 3600 && strcmp(tm_lon68.tm_zone, "BST") == 0);
	expect_zone_at(-898041600, 7200, 1, "BDST");

	TZ_CHECK(setenv("TZ", "/host-zoneinfo/Australia/Lord_Howe", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 39600, 1, "+11");
	expect_zone_at(1721001600, 37800, 0, "+1030");

	TZ_CHECK(setenv("TZ", "/host-zoneinfo/Antarctica/Troll", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 0, 0, "+00");
	expect_zone_at(1721001600, 7200, 1, "+02");

	TZ_CHECK(setenv("TZ", "/host-zoneinfo/Pacific/Chatham", 1) == 0);
	tzset();
	expect_zone_at(1705276800, 49500, 1, "+1345");
	expect_zone_at(1721001600, 45900, 0, "+1245");

	TZ_CHECK(setenv("TZ", "/host-zoneinfo/Asia/Hebron", 1) == 0);
	tzset();
	expect_zone_at(3699734399LL, 7200, 0, "EET");
	expect_zone_at(3699734400LL, 10800, 1, "EEST");
}

static void check_formatters(const struct tm *tm, const char *want)
{
	char out[128];
	wchar_t wout[128];
	memset(out, 0x5a, sizeof out);
	size_t n = strftime(out, sizeof out, "[%Z]", tm);
	size_t wlen = strlen(want);
	TZ_CHECK(n == wlen + 2);
	TZ_CHECK(out[0] == '[' && memcmp(out + 1, want, wlen) == 0 && out[wlen + 1] == ']' && out[wlen + 2] == '\0');

	size_t wn = wcsftime(wout, sizeof wout / sizeof wout[0], L"[%Z]", tm);
	TZ_CHECK(wn == wlen + 2);
	TZ_CHECK(wout[0] == L'[' && wout[wlen + 1] == L']' && wout[wlen + 2] == L'\0');
	for (size_t i = 0; i < wlen; i++) TZ_CHECK(wout[1 + i] == (wchar_t)(unsigned char)want[i]);
}

static void test_oversize_and_pointer_stability(void)
{
	const char *p = "/tmp/oversize.tzif";
	char over31[41];
	char over100[141];
	memset(over31, 'A', 40);
	over31[40] = '\0';
	memset(over100, 'B', 140);
	over100[140] = '\0';

	/* Oversized first physical designations (>31 B and >100 B) yield "" while preserving offset & DST */
	write_simple_tzif(p, 14400, 1, over31, "");
	TZ_CHECK(setenv("TZ", p, 1) == 0);
	tzset();
	expect_zone_at(1705276800, 14400, 1, "");
	TZ_CHECK(tzname[0][0] == '\0' && tzname[1][0] == '\0');

	struct tm tm;
	time_t epoch = 1705276800;
	TZ_CHECK(localtime_r(&epoch, &tm) == &tm);
	check_formatters(&tm, "");

	write_simple_tzif(p, -10800, 0, over100, "");
	tzset();
	expect_zone_at(1705276800, -10800, 0, "");
	TZ_CHECK(localtime_r(&epoch, &tm) == &tm);
	check_formatters(&tm, "");

	/* Caller-supplied tm.tm_zone > 100 B must be bounded & NUL-terminated inside buf[100] */
	char caller_long[151];
	char want99[100];
	memset(caller_long, 'X', 150);
	caller_long[150] = '\0';
	memset(want99, 'X', 99);
	want99[99] = '\0';
	tm.tm_isdst = 0;
	tm.tm_zone = caller_long;
	check_formatters(&tm, want99);

	/* Retained tm_zone pointer stability across zone switches, switch-backs, and equal-sized reloads */
	write_simple_tzif("/tmp/z1.tzif", 3600, 0, "ZONEA", "");
	write_simple_tzif("/tmp/z2.tzif", 7200, 0, "ZONEB", "");
	TZ_CHECK(setenv("TZ", "/tmp/z1.tzif", 1) == 0);
	tzset();
	struct tm tm_a1, tm_b, tm_a2;
	TZ_CHECK(localtime_r(&epoch, &tm_a1) == &tm_a1);
	const char *ptr_a1 = tm_a1.tm_zone;
	TZ_CHECK(strcmp(ptr_a1, "ZONEA") == 0);

	TZ_CHECK(setenv("TZ", "/tmp/z2.tzif", 1) == 0);
	tzset();
	TZ_CHECK(localtime_r(&epoch, &tm_b) == &tm_b);
	TZ_CHECK(strcmp(ptr_a1, "ZONEA") == 0);
	TZ_CHECK(strcmp(tm_b.tm_zone, "ZONEB") == 0);

	/* Equal-sized overwrite & switch-back */
	write_simple_tzif("/tmp/z2.tzif", 10800, 0, "ZONEC", "");
	tzset();
	TZ_CHECK(strcmp(ptr_a1, "ZONEA") == 0);
	TZ_CHECK(strcmp(tm_b.tm_zone, "ZONEB") == 0);

	TZ_CHECK(setenv("TZ", "/tmp/z1.tzif", 1) == 0);
	tzset();
	TZ_CHECK(localtime_r(&epoch, &tm_a2) == &tm_a2);
	TZ_CHECK(tm_a2.tm_zone == ptr_a1);
	check_formatters(&tm_a1, "ZONEA");
	check_formatters(&tm_b, "ZONEB");
}

static void test_intern_cap_entries(void)
{
	/* Independently exhaust 512 entries with 4-byte names (512 * 5 = 2560 B << 8192 B) */
	const char *p = "/tmp/cap_ent.tzif";
	const char *saved_ptrs[512];
	char name[8];
	time_t epoch = 1705276800;

	TZ_CHECK(setenv("TZ", p, 1) == 0);
	for (int i = 0; i < 512; i++) {
		snprintf(name, sizeof name, "E%03d", i);
		write_simple_tzif(p, 3600 + i, 0, name, "");
		tzset();
		struct tm tm;
		TZ_CHECK(localtime_r(&epoch, &tm) == &tm);
		TZ_CHECK(strcmp(tm.tm_zone, name) == 0);
		saved_ptrs[i] = tm.tm_zone;
	}

	/* First previously unseen name after 512 entries -> "" with real offset & DST preserved */
	write_simple_tzif(p, 19800, 1, "NEWZ", "");
	tzset();
	struct tm tm_sat;
	TZ_CHECK(localtime_r(&epoch, &tm_sat) == &tm_sat);
	TZ_CHECK(tm_sat.tm_gmtoff == 19800 && tm_sat.tm_isdst == 1);
	TZ_CHECK(tm_sat.tm_zone[0] == '\0' && tzname[0][0] == '\0' && tzname[1][0] == '\0');
	check_formatters(&tm_sat, "");

	/* Already-interned names remain reusable and return exact same pointers after saturation */
	write_simple_tzif(p, 3600, 0, "E000", "");
	tzset();
	struct tm tm_reuse;
	TZ_CHECK(localtime_r(&epoch, &tm_reuse) == &tm_reuse);
	TZ_CHECK(tm_reuse.tm_zone == saved_ptrs[0]);
	TZ_CHECK(strcmp(saved_ptrs[511], "E511") == 0);
	check_formatters(&tm_reuse, "E000");
}

static void test_intern_cap_bytes(void)
{
	/* Independently exhaust 8192 bytes with 31-byte names (256 * 32 = 8192 B; 256 << 512 entries) */
	const char *p = "/tmp/cap_byt.tzif";
	const char *saved_first = NULL;
	char name[32];
	time_t epoch = 1705276800;

	TZ_CHECK(setenv("TZ", p, 1) == 0);
	for (int i = 0; i < 256; i++) {
		snprintf(name, sizeof name, "B%03dXXXXXXXXXXXXXXXXXXXXXXXXXXX", i);
		TZ_CHECK(strlen(name) == 31);
		write_simple_tzif(p, 7200 + i, 0, name, "");
		tzset();
		struct tm tm;
		TZ_CHECK(localtime_r(&epoch, &tm) == &tm);
		TZ_CHECK(strcmp(tm.tm_zone, name) == 0);
		if (i == 0) saved_first = tm.tm_zone;
	}

	/* First previously unseen name (even 3-byte!) -> "" with real offset & DST preserved */
	write_simple_tzif(p, -14400, 1, "EDT", "");
	tzset();
	struct tm tm_sat;
	TZ_CHECK(localtime_r(&epoch, &tm_sat) == &tm_sat);
	TZ_CHECK(tm_sat.tm_gmtoff == -14400 && tm_sat.tm_isdst == 1);
	TZ_CHECK(tm_sat.tm_zone[0] == '\0' && tzname[0][0] == '\0' && tzname[1][0] == '\0');
	check_formatters(&tm_sat, "");

	/* Already-interned name remains reusable after byte saturation */
	write_simple_tzif(p, 7200, 0, "B000XXXXXXXXXXXXXXXXXXXXXXXXXXX", "");
	tzset();
	struct tm tm_reuse;
	TZ_CHECK(localtime_r(&epoch, &tm_reuse) == &tm_reuse);
	TZ_CHECK(tm_reuse.tm_zone == saved_first);
	check_formatters(&tm_reuse, "B000XXXXXXXXXXXXXXXXXXXXXXXXXXX");
}

int main(int argc, char **argv)
{
	if (argc < 2) return 2;
	const char *mode = argv[1];
	if (strcmp(mode, "core") == 0) {
		test_whole_seconds();
		test_v1_v2_v3_valid_and_malformed();
		test_malformed_posix_tz();
		test_offset_extremes_and_wide_mktime();
		test_type0_zero_one_trans_and_rothera();
		test_legal_dst_and_dispatch();
		test_year_boundary_dst_rules();
		test_extended_hours_in_env();
		test_v4_file();
		test_repeated_hour_and_positive_isdst();
		test_host_zoneinfo_if_present();
		puts("core ok");
		return 0;
	}
	if (strcmp(mode, "oversize") == 0) {
		test_oversize_and_pointer_stability();
		puts("oversize ok");
		return 0;
	}
	if (strcmp(mode, "cap-entries") == 0) {
		test_intern_cap_entries();
		puts("cap-entries ok");
		return 0;
	}
	if (strcmp(mode, "cap-bytes") == 0) {
		test_intern_cap_bytes();
		puts("cap-bytes ok");
		return 0;
	}
	return 2;
}
