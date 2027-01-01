#ifndef __wasilibc_unmodified_upstream // Match upstream musl's -D_XOPEN_SOURCE=700 so <strings.h>'s index() doesn't collide with static names
#define _XOPEN_SOURCE 700
#endif
#include "time_impl.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef __wasilibc_unmodified_upstream
#include <wasi/waffle_cancel.h>
#endif
#include "atomic.h"
#include "fork_impl.h"
#include "libc.h"
#include "lock.h"

#define malloc __libc_malloc
#define calloc undef
#define realloc undef
#define free __libc_free

enum {
	TZ_MAX_FILE_BYTES = 65536,
	TZ_HEADER_BYTES = 44,
	TZ_TTINFO_BYTES = 6,
	TZ_LEAP_V1_BYTES = 8,
	TZ_LEAP_V2_BYTES = 12,
	TZ_TRANS_V1_BYTES = 4,
	TZ_TRANS_V2_BYTES = 8,
	TZ_SCALE_V1 = 2,
	TZ_SCALE_V2 = 3,
	TZ_UTC_OFF_MIN = -89999,
	TZ_UTC_OFF_MAX = 93599,
	TZ_ZONE_HOURS_MAX = 25,
	TZ_RULE_HOURS_V2_MAX = 24,
	TZ_RULE_HOURS_V3_MAX = 167,
	TZ_RULE_MINUTES_MAX = 59,
	TZ_RULE_SECONDS_MAX = 59,
	TZ_RULE_MONTH_MIN = 1,
	TZ_RULE_MONTH_MAX = 12,
	TZ_RULE_WEEK_MIN = 1,
	TZ_RULE_WEEK_MAX = 5,
	TZ_RULE_WDAY_MAX = 6,
	TZ_RULE_JDAY_MIN = 1,
	TZ_RULE_JDAY_MAX = 365,
	TZ_RULE_DEFAULT_SECS = 7200,
	TZ_NAME_MIN_LEN = 3,
	TZ_INTERN_MAX_ENTRIES = 512,
	TZ_INTERN_MAX_BYTES = 8192,
	TZ_INTERN_MAX_LEN = 31,
	TZ_EXPLICIT_RETRY_LIMIT = 64,
};

enum tz_read_status {
	TZ_READ_OK = 0,
	TZ_READ_MISSING = 1,
	TZ_READ_INVALID = 2,
	TZ_READ_TRANSIENT = 3,
};

enum tz_rule_kind {
	TZ_RULE_JULIAN_ZERO = 0,
	TZ_RULE_JULIAN_ONE = 'J',
	TZ_RULE_MONTH_WEEK_DAY = 'M',
};

static const char tz_magic[4] = { 'T', 'Z', 'i', 'f' };
static const char tz_default_path[] = "/etc/localtime";
static const char empty_tzname[] = "";
static const char tz_search_paths[] =
	"/usr/share/zoneinfo/\0/share/zoneinfo/\0/etc/zoneinfo/\0";

struct tzif_block {
	const unsigned char *trans;
	const unsigned char *index;
	const unsigned char *types;
	const unsigned char *abbrevs;
	size_t trans_cnt;
	size_t type_cnt;
	size_t char_cnt;
	size_t block_end;
	int scale;
	unsigned char version;
};

struct tz_snapshot {
	volatile int refs;
	unsigned char *zi;
	const unsigned char *trans;
	const unsigned char *index;
	const unsigned char *types;
	const unsigned char *abbrevs;
	size_t trans_cnt;
	size_t type_cnt;
	int trans_scale;
	int has_footer;
	int has_rules;
	int daylight;
	int32_t std_off;
	int32_t dst_off;
	int r0[5];
	int r1[5];
	const char *tzname[2];
	char *key;
	char raw_std[TZ_INTERN_MAX_LEN + 2];
	char raw_dst[TZ_INTERN_MAX_LEN + 2];
	const char *type_names[];
};

long  __timezone = 0;
int   __daylight = 0;
char *__tzname[2] = { 0, 0 };

weak_alias(__timezone, timezone);
weak_alias(__daylight, daylight);
weak_alias(__tzname, tzname);

#ifdef __wasm_atomics__
DECLARE_STRONG_LOCK(__waffle_tz_lock, hidden);
#define lock __waffle_tz_lock
#else
DECLARE_STRONG_LOCK(lock, static);
#endif

static struct tz_snapshot utc_snapshot = {
	.refs = 1,
	.tzname = { __utc, __utc },
};

static struct tz_snapshot *current_snap;
static uint64_t tz_gen;
static int tz_loaded;

static char intern_pool[TZ_INTERN_MAX_BYTES];
static const char *intern_entries[TZ_INTERN_MAX_ENTRIES];
static size_t intern_count;
static size_t intern_used;

static uint32_t zi_read32(const unsigned char *z)
{
	return ((uint32_t)z[0] << 24) | ((uint32_t)z[1] << 16) |
	       ((uint32_t)z[2] << 8) | (uint32_t)z[3];
}

static int64_t read_trans_time(const unsigned char *trans, int scale, size_t idx)
{
	const unsigned char *p = trans + (idx << scale);
	uint64_t hi = zi_read32(p);
	if (scale == TZ_SCALE_V2) {
		return (int64_t)((hi << 32) | zi_read32(p + 4));
	}
	return (int64_t)(int32_t)hi;
}

static int32_t type_utoff(const struct tz_snapshot *snap, size_t idx)
{
	return (int32_t)zi_read32(snap->types + TZ_TTINFO_BYTES * idx);
}

static int type_isdst(const struct tz_snapshot *snap, size_t idx)
{
	return snap->types[TZ_TTINFO_BYTES * idx + 4];
}

static int is_before_trans(int64_t t, int64_t off, int64_t trans_time)
{
	if (off > 0 && t < INT64_MIN + off) return 1;
	if (off < 0 && t > INT64_MAX + off) return 0;
	return (t - off) < trans_time;
}

static int is_transient_errno(int err)
{
	return err == EINTR || err == EAGAIN || err == EIO ||
	       err == ENOMEM || err == EMFILE || err == ENFILE;
}

static int is_missing_errno(int err)
{
	return err == ENOENT || err == ENOTDIR;
}

static void tz_snapshot_retain(struct tz_snapshot *snap)
{
	if (!snap || snap == &utc_snapshot) return;
	a_fetch_add(&snap->refs, 1);
}

static void tz_snapshot_free(struct tz_snapshot *snap)
{
	if (!snap || snap == &utc_snapshot) return;
	if (snap->zi) free(snap->zi);
	free(snap);
}

void __tz_release_snapshot(struct tz_snapshot *snap)
{
	if (!snap || snap == &utc_snapshot) return;
	if (a_fetch_add(&snap->refs, -1) == 1) tz_snapshot_free(snap);
}

static const char *intern_designation_locked(const char *s)
{
	if (!s || !*s) return empty_tzname;
	if (!strcmp(s, __utc)) return __utc;

	size_t len = strnlen(s, TZ_INTERN_MAX_LEN + 1);
	if (len > TZ_INTERN_MAX_LEN) return empty_tzname;

	for (size_t i = 0; i < intern_count; i++) {
		if (!strcmp(intern_entries[i], s)) return intern_entries[i];
	}

	size_t need = len + 1;
	if (intern_count >= TZ_INTERN_MAX_ENTRIES) return empty_tzname;
	if (need > TZ_INTERN_MAX_BYTES - intern_used) return empty_tzname;

	char *slot = intern_pool + intern_used;
	memcpy(slot, s, need);
	intern_used += need;
	intern_entries[intern_count++] = slot;
	return slot;
}

static int is_quoted_tz_char(unsigned char ch)
{
	if (ch >= 'A' && ch <= 'Z') return 1;
	if (ch >= 'a' && ch <= 'z') return 1;
	if (ch >= '0' && ch <= '9') return 1;
	return ch == '+' || ch == '-';
}

static int parse_quoted_tz_name(const char **p, char *dst, size_t cap, int *got_name)
{
	const char *s = *p + 1;
	size_t len = 0;
	while (*s && *s != '>') {
		if (!is_quoted_tz_char((unsigned char)*s)) return 0;
		if (len < cap - 1) dst[len] = *s;
		len++;
		s++;
	}
	if (*s != '>' || len < TZ_NAME_MIN_LEN) return 0;
	dst[len < cap - 1 ? len : cap - 1] = '\0';
	*p = s + 1;
	*got_name = 1;
	return 1;
}

static int parse_tz_name(const char **p, char *dst, size_t cap, int *got_name)
{
	const char *s = *p;
	size_t len = 0;
	*got_name = 0;
	dst[0] = '\0';

	if (*s == '<') return parse_quoted_tz_name(p, dst, cap, got_name);

	while (((unsigned char)*s | 32U) - 'a' < 26U) {
		if (len < cap - 1) dst[len] = *s;
		len++;
		s++;
	}
	if (len == 0) return 1;
	if (len < TZ_NAME_MIN_LEN) return 0;
	dst[len < cap - 1 ? len : cap - 1] = '\0';
	*p = s;
	*got_name = 1;
	return 1;
}

static int parse_uint_bounded(const char **p, unsigned max_val, unsigned *out)
{
	if ((unsigned char)(**p - '0') >= 10U) return 0;
	unsigned val = 0;
	while ((unsigned char)(**p - '0') < 10U) {
		unsigned digit = (unsigned)(**p - '0');
		if (digit > max_val || val > (max_val - digit) / 10U) return 0;
		val = val * 10U + digit;
		(*p)++;
	}
	*out = val;
	return 1;
}

static int parse_hms(const char **p, unsigned max_hours, int64_t *out_mag)
{
	unsigned hh = 0, mm = 0, ss = 0;
	if (!parse_uint_bounded(p, max_hours, &hh)) return 0;
	if (**p != ':') {
		*out_mag = (int64_t)hh * 3600;
		return 1;
	}
	(*p)++;
	if (!parse_uint_bounded(p, TZ_RULE_MINUTES_MAX, &mm)) return 0;
	if (**p == ':') {
		(*p)++;
		if (!parse_uint_bounded(p, TZ_RULE_SECONDS_MAX, &ss)) return 0;
	}
	*out_mag = (int64_t)hh * 3600 + (int64_t)mm * 60 + (int64_t)ss;
	return 1;
}

static int parse_zone_offset(const char **p, int32_t *out_posix_off)
{
	int neg = 0;
	if (**p == '-') {
		neg = 1;
		(*p)++;
	} else if (**p == '+') {
		(*p)++;
	}

	int64_t mag = 0;
	if (!parse_hms(p, TZ_ZONE_HOURS_MAX, &mag)) return 0;

	int64_t posix_off = neg ? -mag : mag;
	int64_t utoff = -posix_off;
	if (utoff < TZ_UTC_OFF_MIN || utoff > TZ_UTC_OFF_MAX) return 0;
	*out_posix_off = (int32_t)posix_off;
	return 1;
}

static int parse_rule_time(const char **p, int is_v3, int *out_secs)
{
	int neg = 0;
	if (**p == '-') {
		if (!is_v3) return 0;
		neg = 1;
		(*p)++;
	} else if (**p == '+') {
		if (!is_v3) return 0;
		(*p)++;
	}

	unsigned max_hours = is_v3 ? TZ_RULE_HOURS_V3_MAX : TZ_RULE_HOURS_V2_MAX;
	int64_t mag = 0;
	if (!parse_hms(p, max_hours, &mag)) return 0;

	int64_t secs = neg ? -mag : mag;
	*out_secs = (int)secs;
	return 1;
}

static int parse_tz_rule(const char **p, int is_v3, int rule[5])
{
	if (**p == TZ_RULE_MONTH_WEEK_DAY) {
		unsigned m = 0, n = 0, d = 0;
		(*p)++;
		if (!parse_uint_bounded(p, TZ_RULE_MONTH_MAX, &m) || m < TZ_RULE_MONTH_MIN) return 0;
		if (**p != '.') return 0;
		(*p)++;
		if (!parse_uint_bounded(p, TZ_RULE_WEEK_MAX, &n) || n < TZ_RULE_WEEK_MIN) return 0;
		if (**p != '.') return 0;
		(*p)++;
		if (!parse_uint_bounded(p, TZ_RULE_WDAY_MAX, &d)) return 0;
		rule[0] = TZ_RULE_MONTH_WEEK_DAY;
		rule[1] = (int)m;
		rule[2] = (int)n;
		rule[3] = (int)d;
	} else if (**p == TZ_RULE_JULIAN_ONE) {
		unsigned day = 0;
		(*p)++;
		if (!parse_uint_bounded(p, TZ_RULE_JDAY_MAX, &day) || day < TZ_RULE_JDAY_MIN) return 0;
		rule[0] = TZ_RULE_JULIAN_ONE;
		rule[1] = (int)day;
		rule[2] = 0;
		rule[3] = 0;
	} else {
		unsigned day = 0;
		if (!parse_uint_bounded(p, TZ_RULE_JDAY_MAX, &day)) return 0;
		rule[0] = TZ_RULE_JULIAN_ZERO;
		rule[1] = (int)day;
		rule[2] = 0;
		rule[3] = 0;
	}

	if (**p == '/') {
		(*p)++;
		return parse_rule_time(p, is_v3, &rule[4]);
	}
	rule[4] = TZ_RULE_DEFAULT_SECS;
	return 1;
}

static int parse_posix_dst_part(const char **p, char end_ch, int is_v3, struct tz_snapshot *snap)
{
	snap->daylight = 1;
	if (**p == '+' || **p == '-' || ((unsigned char)(**p - '0') < 10U)) {
		if (!parse_zone_offset(p, &snap->dst_off)) return 0;
	} else {
		int64_t def_posix = (int64_t)snap->std_off - 3600;
		int64_t def_utoff = -def_posix;
		if (def_utoff < TZ_UTC_OFF_MIN || def_utoff > TZ_UTC_OFF_MAX) return 0;
		snap->dst_off = (int32_t)def_posix;
	}

	if (**p == end_ch) {
		snap->has_rules = 0;
		return 1;
	}
	if (**p != ',') return 0;
	(*p)++;
	if (!parse_tz_rule(p, is_v3, snap->r0)) return 0;
	if (**p != ',') return 0;
	(*p)++;
	if (!parse_tz_rule(p, is_v3, snap->r1)) return 0;
	if (**p != end_ch) return 0;
	snap->has_rules = 1;
	return 1;
}

static int parse_posix_tz(const char *str, char end_ch, int is_v3, int allow_bare_utc, struct tz_snapshot *snap)
{
	const char *p = str;
	int got_std = 0;
	if (!parse_tz_name(&p, snap->raw_std, sizeof snap->raw_std, &got_std) || !got_std) return 0;

	if (allow_bare_utc && *p == end_ch) {
		if (!strcmp(snap->raw_std, "UTC") || !strcmp(snap->raw_std, "GMT")) {
			snap->std_off = 0;
			snap->dst_off = 0;
			snap->daylight = 0;
			snap->has_rules = 0;
			snap->raw_dst[0] = '\0';
			return 1;
		}
		return 0;
	}

	if (!parse_zone_offset(&p, &snap->std_off)) return 0;
	if (*p == end_ch) {
		snap->dst_off = snap->std_off;
		snap->daylight = 0;
		snap->has_rules = 0;
		snap->raw_dst[0] = '\0';
		return 1;
	}

	int got_dst = 0;
	if (!parse_tz_name(&p, snap->raw_dst, sizeof snap->raw_dst, &got_dst) || !got_dst) return 0;
	return parse_posix_dst_part(&p, end_ch, is_v3, snap);
}

static int is_posix_tz_form(const char *s)
{
	if (!s || *s == ':' || *s == '/' || *s == '.') return 0;
	const char *p = s;
	char dummy[TZ_INTERN_MAX_LEN + 2];
	int got = 0;
	if (!parse_tz_name(&p, dummy, sizeof dummy, &got) || !got) return 0;
	if (*p == '+' || *p == '-' || ((unsigned char)(*p - '0') < 10U)) return 1;
	if (*p == '\0' && (!strcmp(dummy, "UTC") || !strcmp(dummy, "GMT"))) return 1;
	return 0;
}

static struct tz_snapshot *alloc_snapshot(size_t type_cnt, const char *key)
{
	size_t key_len = strlen(key);
	size_t total = offsetof(struct tz_snapshot, type_names) +
	               type_cnt * sizeof(const char *) + key_len + 1;
	struct tz_snapshot *snap = malloc(total);
	if (!snap) return 0;
	memset(snap, 0, offsetof(struct tz_snapshot, type_names) + type_cnt * sizeof(const char *));
	snap->refs = 1;
	snap->type_cnt = type_cnt;
	snap->key = (char *)(snap->type_names + type_cnt);
	memcpy(snap->key, key, key_len + 1);
	return snap;
}

static struct tz_snapshot *build_utc_snapshot(const char *key)
{
	struct tz_snapshot *snap = alloc_snapshot(0, key);
	if (!snap) return 0;
	memcpy(snap->raw_std, __utc, 4);
	return snap;
}

static int advance_section(size_t *pos, uint32_t count, size_t elem_size, size_t limit)
{
	size_t rem = limit - *pos;
	if (elem_size && (size_t)count > rem / elem_size) return 0;
	*pos += (size_t)count * elem_size;
	return 1;
}

static int parse_tzif_block(const unsigned char *buf, size_t total, size_t offset,
                            int is_v2, unsigned char expected_ver, struct tzif_block *out)
{
	if (offset > total || total - offset < TZ_HEADER_BYTES) return 0;
	const unsigned char *hdr = buf + offset;
	if (memcmp(hdr, tz_magic, sizeof tz_magic) != 0) return 0;

	unsigned char ver = hdr[4];
	if (!is_v2 && ver != '\0' && ver != '2' && ver != '3' && ver != '4') return 0;
	if (is_v2 && ver != expected_ver) return 0;

	uint32_t isutcnt = zi_read32(hdr + 20);
	uint32_t isstdcnt = zi_read32(hdr + 24);
	uint32_t leapcnt = zi_read32(hdr + 28);
	uint32_t timecnt = zi_read32(hdr + 32);
	uint32_t typecnt = zi_read32(hdr + 36);
	uint32_t charcnt = zi_read32(hdr + 40);

	if (typecnt == 0 || charcnt == 0) return 0;
	if (isstdcnt != 0 && isstdcnt != typecnt) return 0;
	if (isutcnt != 0 && isutcnt != typecnt) return 0;

	size_t pos = offset + TZ_HEADER_BYTES;
	size_t trans_elem = is_v2 ? TZ_TRANS_V2_BYTES : TZ_TRANS_V1_BYTES;
	size_t leap_elem = is_v2 ? TZ_LEAP_V2_BYTES : TZ_LEAP_V1_BYTES;

	size_t trans_off = pos;
	if (!advance_section(&pos, timecnt, trans_elem, total)) return 0;
	size_t index_off = pos;
	if (!advance_section(&pos, timecnt, 1, total)) return 0;
	size_t types_off = pos;
	if (!advance_section(&pos, typecnt, TZ_TTINFO_BYTES, total)) return 0;
	size_t abbrevs_off = pos;
	if (!advance_section(&pos, charcnt, 1, total)) return 0;
	if (!advance_section(&pos, leapcnt, leap_elem, total)) return 0;
	if (!advance_section(&pos, isstdcnt, 1, total)) return 0;
	if (!advance_section(&pos, isutcnt, 1, total)) return 0;

	out->trans = buf + trans_off;
	out->index = buf + index_off;
	out->types = buf + types_off;
	out->abbrevs = buf + abbrevs_off;
	out->trans_cnt = timecnt;
	out->type_cnt = typecnt;
	out->char_cnt = charcnt;
	out->block_end = pos;
	out->scale = is_v2 ? TZ_SCALE_V2 : TZ_SCALE_V1;
	out->version = ver;
	return 1;
}

static int validate_active_block(const struct tzif_block *blk)
{
	if (blk->abbrevs[blk->char_cnt - 1] != '\0') return 0;

	int64_t prev = 0;
	for (size_t i = 0; i < blk->trans_cnt; i++) {
		int64_t cur = read_trans_time(blk->trans, blk->scale, i);
		if (i > 0 && cur <= prev) return 0;
		if (blk->index[i] >= blk->type_cnt) return 0;
		prev = cur;
	}

	for (size_t i = 0; i < blk->type_cnt; i++) {
		const unsigned char *p = blk->types + TZ_TTINFO_BYTES * i;
		int32_t utoff = (int32_t)zi_read32(p);
		if (utoff < TZ_UTC_OFF_MIN || utoff > TZ_UTC_OFF_MAX) return 0;
		if (p[4] > 1) return 0;
		if (p[5] >= blk->char_cnt) return 0;
	}
	return 1;
}

static int validate_footer_framing(const unsigned char *buf, size_t total, size_t footer_start, int *has_footer)
{
	if (total - footer_start < 2) return 0;
	if (buf[footer_start] != '\n' || buf[total - 1] != '\n') return 0;

	for (size_t i = footer_start + 1; i + 1 < total; i++) {
		if (buf[i] == '\n' || buf[i] == '\0') return 0;
	}

	*has_footer = (total - footer_start > 2) ? 1 : 0;
	return 1;
}

static enum tz_read_status build_tzif_snapshot(unsigned char *buf, size_t total, const char *key,
                                               struct tz_snapshot **out_snap)
{
	struct tzif_block v1, active;
	if (!parse_tzif_block(buf, total, 0, 0, 0, &v1)) return TZ_READ_INVALID;

	int has_footer = 0;
	/* Version 4 differs from 3 only in its leap seconds, which are not used here. */
	int is_v3 = (v1.version == '3' || v1.version == '4');
	if (v1.version == '\0') {
		active = v1;
	} else {
		if (!parse_tzif_block(buf, total, v1.block_end, 1, v1.version, &active))
			return TZ_READ_INVALID;
		if (!validate_footer_framing(buf, total, active.block_end, &has_footer))
			return TZ_READ_INVALID;
	}

	if (!validate_active_block(&active)) return TZ_READ_INVALID;

	struct tz_snapshot *snap = alloc_snapshot(active.type_cnt, key);
	if (!snap) return TZ_READ_TRANSIENT;

	snap->zi = buf;
	snap->trans = active.trans;
	snap->index = active.index;
	snap->types = active.types;
	snap->abbrevs = active.abbrevs;
	snap->trans_cnt = active.trans_cnt;
	snap->type_cnt = active.type_cnt;
	snap->trans_scale = active.scale;
	snap->has_footer = has_footer;

	if (has_footer) {
		const char *footer = (const char *)(buf + active.block_end + 1);
		if (!parse_posix_tz(footer, '\n', is_v3, 0, snap)) {
			snap->zi = 0;
			tz_snapshot_free(snap);
			return TZ_READ_INVALID;
		}
	}

	*out_snap = snap;
	return TZ_READ_OK;
}

static enum tz_read_status read_tzfile_fd(int fd, size_t expected, unsigned char **out_buf, size_t *out_size)
{
	size_t cap = expected + 1;
	unsigned char *buf = malloc(cap);
	if (!buf) return TZ_READ_TRANSIENT;

	size_t total = 0;
	for (;;) {
		ssize_t n = __read_nocancel(fd, buf + total, cap - total);
		if (n == 0) break;
		if (n < 0) {
			int err = errno;
			free(buf);
			return is_transient_errno(err) ? TZ_READ_TRANSIENT : TZ_READ_INVALID;
		}
		total += (size_t)n;
		if (total > expected) {
			free(buf);
			return TZ_READ_TRANSIENT;
		}
	}

	*out_buf = buf;
	*out_size = total;
	return TZ_READ_OK;
}

static enum tz_read_status read_tzfile(const char *pathname, unsigned char **out_buf, size_t *out_size)
{
	int fd = __open_nocancel(pathname, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
	if (fd < 0) {
		int err = errno;
		if (is_transient_errno(err)) return TZ_READ_TRANSIENT;
		if (is_missing_errno(err)) return TZ_READ_MISSING;
		return TZ_READ_INVALID;
	}

	struct stat st;
	if (fstat(fd, &st) < 0) {
		int err = errno;
		__close_nocancel(fd);
		return is_transient_errno(err) ? TZ_READ_TRANSIENT : TZ_READ_INVALID;
	}
	if (!S_ISREG(st.st_mode)) {
		__close_nocancel(fd);
		return TZ_READ_INVALID;
	}
	if (st.st_size < TZ_HEADER_BYTES || st.st_size > TZ_MAX_FILE_BYTES) {
		__close_nocancel(fd);
		return TZ_READ_INVALID;
	}

	enum tz_read_status status = read_tzfile_fd(fd, (size_t)st.st_size, out_buf, out_size);
	__close_nocancel(fd);
	return status;
}

static enum tz_read_status read_tzfile_search(const char *name, unsigned char **out_buf, size_t *out_size)
{
	size_t name_len = strlen(name);
	if (name_len == 0 || name_len > NAME_MAX || strchr(name, '.')) return TZ_READ_MISSING;

	char buf[NAME_MAX + 25];
	char *pathname = buf + 24;
	memcpy(pathname, name, name_len + 1);

	for (const char *try = tz_search_paths; *try; ) {
		size_t dir_len = strlen(try);
		memcpy(pathname - dir_len, try, dir_len);
		enum tz_read_status st = read_tzfile(pathname - dir_len, out_buf, out_size);
		if (st != TZ_READ_MISSING) return st;
		try += dir_len + 1;
	}
	return TZ_READ_MISSING;
}

static enum tz_read_status load_tzfile_candidate(const char *tz_key, struct tz_snapshot **out_snap)
{
	const char *path = tz_key[0] == ':' ? tz_key + 1 : tz_key;
	if (!*path) {
		*out_snap = build_utc_snapshot(tz_key);
		return *out_snap ? TZ_READ_INVALID : TZ_READ_TRANSIENT;
	}

	unsigned char *buf = 0;
	size_t size = 0;
	enum tz_read_status st;
	if (path[0] == '/' || path[0] == '.') {
		st = read_tzfile(path, &buf, &size);
	} else {
		st = read_tzfile_search(path, &buf, &size);
	}

	if (st == TZ_READ_TRANSIENT) return TZ_READ_TRANSIENT;
	if (st == TZ_READ_OK) {
		st = build_tzif_snapshot(buf, size, tz_key, out_snap);
		if (st == TZ_READ_OK) return TZ_READ_OK;
		free(buf);
		if (st == TZ_READ_TRANSIENT) return TZ_READ_TRANSIENT;
	}

	*out_snap = build_utc_snapshot(tz_key);
	return *out_snap ? TZ_READ_INVALID : TZ_READ_TRANSIENT;
}

static void intern_tzif_types_locked(struct tz_snapshot *snap)
{
	for (size_t i = 0; i < snap->type_cnt; i++) {
		unsigned char abbr_idx = snap->types[TZ_TTINFO_BYTES * i + 5];
		const char *raw = (const char *)snap->abbrevs + abbr_idx;
		snap->type_names[i] = intern_designation_locked(raw);
	}
}

static void populate_tzif_globals_locked(struct tz_snapshot *snap)
{
	snap->tzname[0] = 0;
	snap->tzname[1] = 0;
	snap->daylight = 0;
	snap->std_off = 0;
	snap->dst_off = 0;

	for (size_t i = 0; i < snap->type_cnt; i++) {
		int isdst = type_isdst(snap, i);
		int32_t utoff = type_utoff(snap, i);
		if (!isdst && !snap->tzname[0]) {
			snap->tzname[0] = snap->type_names[i];
			snap->std_off = -utoff;
		}
		if (isdst && !snap->tzname[1]) {
			snap->tzname[1] = snap->type_names[i];
			snap->dst_off = -utoff;
			snap->daylight = 1;
		}
	}

	if (!snap->tzname[0]) {
		snap->tzname[0] = snap->tzname[1] ? snap->tzname[1] : __utc;
		snap->std_off = snap->daylight ? snap->dst_off : 0;
	}
	if (!snap->daylight) {
		snap->tzname[1] = snap->tzname[0];
		snap->dst_off = snap->std_off;
	}
}

static void intern_snapshot_designations_locked(struct tz_snapshot *snap)
{
	if (snap->zi) intern_tzif_types_locked(snap);
	if (snap->zi && !snap->has_footer) {
		populate_tzif_globals_locked(snap);
		return;
	}
	snap->tzname[0] = intern_designation_locked(snap->raw_std);
	snap->tzname[1] = snap->daylight
		? intern_designation_locked(snap->raw_dst)
		: snap->tzname[0];
}

static void publish_snapshot_locked(struct tz_snapshot *snap, struct tz_snapshot **out_old)
{
	intern_snapshot_designations_locked(snap);
	tz_gen++;
	*out_old = current_snap;
	current_snap = snap;
	tz_loaded = 1;
	__timezone = snap->std_off;
	__daylight = snap->daylight;
	__tzname[0] = (char *)snap->tzname[0];
	__tzname[1] = (char *)snap->tzname[1];
}

static const char *effective_tz_env(void)
{
	const char *s = getenv("TZ");
	if (!s) return tz_default_path;
	return s;
}

static int is_inline_tz(const char *tz, size_t tz_len)
{
	if (tz_len == 0 || tz_len > PATH_MAX + 1) return 1;
	if (tz[0] == ':' && tz[1] == '\0') return 1;
	return is_posix_tz_form(tz);
}

static struct tz_snapshot *resolve_inline_locked(const char *tz, size_t tz_len, int force_reload,
                                                 struct tz_snapshot **out_old)
{
	const char *key = (tz_len > PATH_MAX + 1) ? "" : tz;
	struct tz_snapshot *snap = alloc_snapshot(0, key);
	if (!snap) {
		if (force_reload || !current_snap || !current_snap->key || strcmp(key, current_snap->key) == 0)
			tz_loaded = 0;
		return &utc_snapshot;
	}

	/* POSIX allows the rule times of a version 3 footer in TZ: signed, up to 167 hours. */
	if (key[0] == '\0' || (key[0] == ':' && key[1] == '\0') ||
	    !parse_posix_tz(key, '\0', 1, 1, snap)) {
		memset(snap->r0, 0, sizeof snap->r0);
		memset(snap->r1, 0, sizeof snap->r1);
		snap->std_off = 0;
		snap->dst_off = 0;
		snap->daylight = 0;
		snap->has_rules = 0;
		snap->raw_dst[0] = '\0';
		memcpy(snap->raw_std, __utc, 4);
	}

	publish_snapshot_locked(snap, out_old);
	tz_snapshot_retain(snap);
	return snap;
}

static struct tz_snapshot *handle_gen_mismatch_locked(struct tz_snapshot *cand, int force_reload,
                                                      char *tz_copy, uint64_t *gen0, int *should_retry)
{
	*should_retry = 0;
	if (!force_reload) {
		struct tz_snapshot *res = current_snap ? current_snap : &utc_snapshot;
		tz_snapshot_retain(res);
		STRONG_UNLOCK(lock);
		__tz_release_snapshot(cand);
		return res;
	}

	const char *fresh_tz = effective_tz_env();
	size_t fresh_len = strlen(fresh_tz);
	if (is_inline_tz(fresh_tz, fresh_len)) {
		struct tz_snapshot *old = 0;
		struct tz_snapshot *res = resolve_inline_locked(fresh_tz, fresh_len, 1, &old);
		STRONG_UNLOCK(lock);
		__tz_release_snapshot(cand);
		__tz_release_snapshot(old);
		return res;
	}

	memcpy(tz_copy, fresh_tz, fresh_len + 1);
	*gen0 = tz_gen;
	STRONG_UNLOCK(lock);
	__tz_release_snapshot(cand);
	*should_retry = 1;
	return 0;
}

static void clear_loaded_if_matching_locked(const char *tz_copy, int force_reload)
{
	if (force_reload || !current_snap || !current_snap->key ||
	    strcmp(tz_copy, current_snap->key) == 0) {
		tz_loaded = 0;
	}
}

static struct tz_snapshot *resolve_file_backed(char *tz_copy, uint64_t gen0, int force_reload)
{
	for (int attempt = 0; attempt < TZ_EXPLICIT_RETRY_LIMIT; attempt++) {
		struct tz_snapshot *cand = 0;
		enum tz_read_status st = load_tzfile_candidate(tz_copy, &cand);

		STRONG_LOCK(lock);
		if (tz_gen != gen0) {
			int should_retry = 0;
			struct tz_snapshot *res = handle_gen_mismatch_locked(cand, force_reload, tz_copy, &gen0, &should_retry);
			if (should_retry) continue;
			return res;
		}

		if (st == TZ_READ_TRANSIENT) {
			clear_loaded_if_matching_locked(tz_copy, force_reload);
			STRONG_UNLOCK(lock);
			__tz_release_snapshot(cand);
			return &utc_snapshot;
		}

		struct tz_snapshot *old = 0;
		publish_snapshot_locked(cand, &old);
		tz_snapshot_retain(cand);
		STRONG_UNLOCK(lock);
		__tz_release_snapshot(old);
		return cand;
	}

	STRONG_LOCK(lock);
	struct tz_snapshot *res = current_snap ? current_snap : &utc_snapshot;
	tz_snapshot_retain(res);
	STRONG_UNLOCK(lock);
	return res;
}

__attribute__((__noinline__))
static struct tz_snapshot *resolve_file_from_locked(const char *tz, size_t tz_len, int force_reload)
{
	uint64_t gen0 = tz_gen;
	char tz_copy[PATH_MAX + 2];
	memcpy(tz_copy, tz, tz_len + 1);
	STRONG_UNLOCK(lock);
	return resolve_file_backed(tz_copy, gen0, force_reload);
}

static struct tz_snapshot *tz_resolve_snapshot(int force_reload)
{
	int saved_errno = errno;
	STRONG_LOCK(lock);

	const char *tz = effective_tz_env();
	size_t tz_len = strlen(tz);
	const char *cache_key = (tz_len > PATH_MAX + 1) ? "" : tz;

	if (!force_reload && tz_loaded && current_snap && current_snap->key &&
	    strcmp(cache_key, current_snap->key) == 0) {
		struct tz_snapshot *res = current_snap;
		tz_snapshot_retain(res);
		STRONG_UNLOCK(lock);
		errno = saved_errno;
		return res;
	}

	if (is_inline_tz(tz, tz_len)) {
		struct tz_snapshot *old = 0;
		struct tz_snapshot *res = resolve_inline_locked(tz, tz_len, force_reload, &old);
		STRONG_UNLOCK(lock);
		__tz_release_snapshot(old);
		errno = saved_errno;
		return res;
	}

	struct tz_snapshot *res = resolve_file_from_locked(tz, tz_len, force_reload);
	errno = saved_errno;
	return res;
}

struct tz_snapshot *__tz_acquire_snapshot(void)
{
	return tz_resolve_snapshot(0);
}

static int candidate_matches_local(const struct tz_snapshot *snap, long long t_local,
                                   int cand_dst, int32_t cand_off)
{
	if (cand_off > 0 && t_local < INT64_MIN + cand_off) return 0;
	if (cand_off < 0 && t_local > INT64_MAX + cand_off) return 0;
	long long t_utc = t_local - (long long)cand_off;
	int got_dst = 0, got_off = 0;
	const char *got_name = 0;
	__secs_to_zone_snap(snap, t_utc, 0, &got_dst, &got_off, 0, &got_name);
	return got_dst == cand_dst && got_off == cand_off;
}

static int try_type_oppoff(const struct tz_snapshot *snap, long long t, int local,
                           int cur_dst, size_t cand_type, int64_t *fallback,
                           int *have_fallback, int64_t *exact)
{
	int cand_dst = type_isdst(snap, cand_type);
	if (cand_dst == cur_dst) return 0;
	int32_t cand_off = type_utoff(snap, cand_type);
	if (!*have_fallback) {
		*fallback = (int64_t)cand_off;
		*have_fallback = 1;
	}
	if (!local || !candidate_matches_local(snap, t, cand_dst, cand_off)) return 0;
	*exact = (int64_t)cand_off;
	return 1;
}

static int try_footer_oppoff(const struct tz_snapshot *snap, long long t, int local,
                             int cur_dst, int64_t *fallback,
                             int *have_fallback, int64_t *exact)
{
	if (!snap->has_footer) return 0;
	if (!cur_dst && !snap->daylight) return 0;
	int32_t cand_off = cur_dst ? -snap->std_off : -snap->dst_off;
	if (!*have_fallback) {
		*fallback = (int64_t)cand_off;
		*have_fallback = 1;
	}
	if (!local || !candidate_matches_local(snap, t, !cur_dst, cand_off)) return 0;
	*exact = (int64_t)cand_off;
	return 1;
}

static int64_t resolve_pre_first_oppoff(const struct tz_snapshot *snap, long long t, int local)
{
	int cur_dst = type_isdst(snap, 0);
	int64_t fallback = (int64_t)type_utoff(snap, 0);
	int have_fallback = 0;
	int64_t exact = 0;

	if (snap->trans_cnt == 0) return fallback;
	if (try_type_oppoff(snap, t, local, cur_dst, snap->index[0], &fallback, &have_fallback, &exact))
		return exact;
	if (snap->trans_cnt == 1 &&
	    try_footer_oppoff(snap, t, local, cur_dst, &fallback, &have_fallback, &exact))
		return exact;
	if (snap->trans_cnt > 1 &&
	    try_type_oppoff(snap, t, local, cur_dst, snap->index[1], &fallback, &have_fallback, &exact))
		return exact;
	return fallback;
}

static int64_t resolve_trans_oppoff(const struct tz_snapshot *snap, long long t, int local, size_t a)
{
	size_t cur = snap->index[a];
	int cur_dst = type_isdst(snap, cur);
	int64_t fallback = (int64_t)type_utoff(snap, cur);
	int have_fallback = 0;
	int64_t exact = 0;

	if (a + 1 < snap->trans_cnt &&
	    try_type_oppoff(snap, t, local, cur_dst, snap->index[a + 1], &fallback, &have_fallback, &exact))
		return exact;
	if (a + 1 == snap->trans_cnt - 1 &&
	    try_footer_oppoff(snap, t, local, cur_dst, &fallback, &have_fallback, &exact))
		return exact;

	size_t prev_type = (a > 0) ? snap->index[a - 1] : 0;
	if (try_type_oppoff(snap, t, local, cur_dst, prev_type, &fallback, &have_fallback, &exact))
		return exact;

	if (a + 2 < snap->trans_cnt &&
	    try_type_oppoff(snap, t, local, cur_dst, snap->index[a + 2], &fallback, &have_fallback, &exact))
		return exact;
	if (a + 2 == snap->trans_cnt - 1 &&
	    try_footer_oppoff(snap, t, local, cur_dst, &fallback, &have_fallback, &exact))
		return exact;
	if (a >= 2 &&
	    try_type_oppoff(snap, t, local, cur_dst, snap->index[a - 2], &fallback, &have_fallback, &exact))
		return exact;
	if (a == 1 &&
	    try_type_oppoff(snap, t, local, cur_dst, 0, &fallback, &have_fallback, &exact))
		return exact;

	return fallback;
}

static int64_t resolve_footer_oppoff(const struct tz_snapshot *snap, long long t, int local,
                                     int f_dst, int32_t f_opp)
{
	if (!local || !snap->zi || snap->trans_cnt == 0) return (int64_t)f_opp;
	if (candidate_matches_local(snap, t, !f_dst, f_opp)) return (int64_t)f_opp;

	int64_t fallback = (int64_t)f_opp;
	int have_fallback = 1;
	int64_t exact = 0;
	size_t n = snap->trans_cnt;

	if (try_type_oppoff(snap, t, 1, f_dst, snap->index[n - 1], &fallback, &have_fallback, &exact))
		return exact;
	size_t prev_type = (n >= 2) ? snap->index[n - 2] : 0;
	if (try_type_oppoff(snap, t, 1, f_dst, prev_type, &fallback, &have_fallback, &exact))
		return exact;
	return fallback;
}

static size_t scan_trans(const struct tz_snapshot *snap, long long t, int local, int64_t *oppoff)
{
	size_t n = snap->trans_cnt;
	if (n == 0) {
		if (snap->has_footer) return (size_t)-1;
		if (oppoff) *oppoff = (int64_t)type_utoff(snap, 0);
		return 0;
	}

	int64_t first = read_trans_time(snap->trans, snap->trans_scale, 0);
	int64_t pre_off = local ? (int64_t)type_utoff(snap, 0) : 0;
	if (is_before_trans(t, pre_off, first)) {
		if (oppoff) *oppoff = resolve_pre_first_oppoff(snap, t, local);
		return 0;
	}

	size_t a = 0;
	size_t rem = n;
	while (rem > 1) {
		size_t m = a + rem / 2;
		int64_t x = read_trans_time(snap->trans, snap->trans_scale, m);
		int64_t off = local ? (int64_t)type_utoff(snap, snap->index[m - 1]) : 0;
		if (is_before_trans(t, off, x)) {
			rem /= 2;
		} else {
			a = m;
			rem -= rem / 2;
		}
	}

	if (a == n - 1 && snap->has_footer) return (size_t)-1;
	if (oppoff) *oppoff = resolve_trans_oppoff(snap, t, local, a);
	return snap->index[a];
}

static int days_in_month(int m, int is_leap)
{
	if (m == 2) return 28 + is_leap;
	return 30 + ((0xad5 >> (m - 1)) & 1);
}

static long long rule_to_secs(const int *rule, long long year)
{
	int is_leap;
	long long t = __year_to_secs(year, &is_leap);
	if (rule[0] != TZ_RULE_MONTH_WEEK_DAY) {
		int x = rule[1];
		if (rule[0] == TZ_RULE_JULIAN_ONE && (x < 60 || !is_leap)) x--;
		return t + 86400LL * x + rule[4];
	}

	int m = rule[1];
	int n = rule[2];
	int d = rule[3];
	t += __month_to_secs(m - 1, is_leap);
	long long rem = (t + 4LL * 86400) % (7LL * 86400);
	if (rem < 0) rem += 7LL * 86400;
	int wday = (int)(rem / 86400);
	int days = d - wday;
	if (days < 0) days += 7;
	if (n == 5 && days + 28 >= days_in_month(m, is_leap)) n = 4;
	return t + 86400LL * (days + 7 * (n - 1)) + rule[4];
}

static int in_any_interval(long long t, const long long start[3], const long long end[3])
{
	for (int i = 0; i < 3; i++) {
		if (t >= start[i] && t < end[i]) return 1;
	}
	return 0;
}

static int is_dst_active_by_rules(const struct tz_snapshot *snap, long long t, int local)
{
	long long y = t / 31556952 + 70;
	while (__year_to_secs(y, 0) > t) y--;
	while (__year_to_secs(y + 1, 0) <= t) y++;

	long long s_loc[3], e_loc[3], s_utc[3], e_utc[3];
	for (int i = 0; i < 3; i++) {
		long long yr = y - 1 + i;
		s_loc[i] = rule_to_secs(snap->r0, yr);
		e_loc[i] = rule_to_secs(snap->r1, yr);
		s_utc[i] = s_loc[i] + (long long)snap->std_off;
		e_utc[i] = e_loc[i] + (long long)snap->dst_off;
	}

	if (s_utc[1] < e_utc[1]) {
		if (!local) return in_any_interval(t, s_utc, e_utc);
		if (e_utc[0] >= s_utc[1] && e_loc[0] < s_loc[1]) e_loc[0] = s_loc[1];
		if (e_utc[1] >= s_utc[2] && e_loc[1] < s_loc[2]) e_loc[1] = s_loc[2];
		return in_any_interval(t, s_loc, e_loc);
	}
	if (s_utc[1] > e_utc[1]) {
		if (!local) return !in_any_interval(t, e_utc, s_utc);
		if (s_utc[0] >= e_utc[1] && s_loc[0] < e_loc[1]) s_loc[0] = e_loc[1];
		if (s_utc[1] >= e_utc[2] && s_loc[1] < e_loc[2]) s_loc[1] = e_loc[2];
		return !in_any_interval(t, e_loc, s_loc);
	}
	return 0;
}

void __secs_to_zone_snap(const struct tz_snapshot *snap, long long t, int local,
                         int *isdst, int *offset, int64_t *oppoff, const char **zonename)
{
	if (snap->zi) {
		int64_t alt_off = 0;
		size_t i = scan_trans(snap, t, local, oppoff ? &alt_off : 0);
		if (i != (size_t)-1) {
			*isdst = type_isdst(snap, i);
			*offset = type_utoff(snap, i);
			*zonename = snap->type_names[i];
			if (oppoff) *oppoff = alt_off;
			return;
		}
	}

	if (snap->daylight && snap->has_rules && is_dst_active_by_rules(snap, t, local)) {
		*isdst = 1;
		*offset = -snap->dst_off;
		if (oppoff) *oppoff = resolve_footer_oppoff(snap, t, local, 1, -snap->std_off);
		*zonename = snap->tzname[1];
		return;
	}

	*isdst = 0;
	*offset = -snap->std_off;
	if (oppoff) *oppoff = resolve_footer_oppoff(snap, t, local, 0, -snap->dst_off);
	*zonename = snap->tzname[0];
}

void __secs_to_zone(long long t, int local, int *isdst, int *offset, int64_t *oppoff, const char **zonename)
{
	struct tz_snapshot *snap = tz_resolve_snapshot(0);
	__secs_to_zone_snap(snap, t, local, isdst, offset, oppoff, zonename);
	__tz_release_snapshot(snap);
}

static void __tzset(void)
{
	struct tz_snapshot *snap = tz_resolve_snapshot(1);
	__tz_release_snapshot(snap);
}

weak_alias(__tzset, tzset);

size_t __tm_to_tzname_r(const struct tm *tm, char *buf, size_t size)
{
	if (!buf || size == 0) return 0;
	STRONG_LOCK(lock);
	const char *p = tm ? tm->__tm_zone : 0;
	if (!p) p = empty_tzname;
	size_t len = strnlen(p, size - 1);
	memcpy(buf, p, len);
	buf[len] = '\0';
	STRONG_UNLOCK(lock);
	return len;
}

int __tzname_to_isdst(const char *restrict *s)
{
	STRONG_LOCK(lock);
	const char *n0 = __tzname[0];
	const char *n1 = __tzname[1];
	STRONG_UNLOCK(lock);

	size_t len = 0;
	if (n0 && *n0 && !strncmp(*s, n0, len = strlen(n0))) {
		*s += len;
		return 0;
	}
	if (n1 && *n1 && !strncmp(*s, n1, len = strlen(n1))) {
		*s += len;
		return 1;
	}
	while (isalpha((unsigned char)**s)) ++*s;
	return -1;
}
