#ifndef WAFFLE_TZ_TEST_UTIL_H
#define WAFFLE_TZ_TEST_UTIL_H

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void tz_fail(const char *expr, int line)
{
	fprintf(stderr, "FAIL line %d: %s (errno=%d)\n", line, expr, errno);
	abort();
}

#define TZ_CHECK(cond) do { if (!(cond)) tz_fail(#cond, __LINE__); } while (0)

struct tz_tt_spec {
	int32_t utoff;
	uint8_t isdst;
	const char *abbr;
};

struct tz_build_spec {
	unsigned char version; /* '\0', '2', or '3' */
	size_t trans_cnt;
	const int64_t *trans;
	const uint8_t *indices;
	size_t type_cnt;
	const struct tz_tt_spec *types;
	const char *footer; /* NULL => no footer (v1 or omit), "" => "\n\n", "EST5..." => "\nEST5...\n" */
};

static void put_be32(unsigned char *dst, uint32_t v)
{
	dst[0] = (unsigned char)(v >> 24);
	dst[1] = (unsigned char)(v >> 16);
	dst[2] = (unsigned char)(v >> 8);
	dst[3] = (unsigned char)v;
}

static void put_be64(unsigned char *dst, uint64_t v)
{
	put_be32(dst, (uint32_t)(v >> 32));
	put_be32(dst + 4, (uint32_t)v);
}

static size_t append_tzif_block(unsigned char *out, size_t pos, size_t cap,
                                const struct tz_build_spec *spec, int is_v2)
{
	char abbr_buf[4096];
	uint8_t abbr_offs[64];
	size_t abbr_len = 0;

	TZ_CHECK(spec->type_cnt > 0 && spec->type_cnt <= 64);
	for (size_t i = 0; i < spec->type_cnt; i++) {
		size_t n = strlen(spec->types[i].abbr) + 1;
		TZ_CHECK(abbr_len < 256 && abbr_len + n <= sizeof abbr_buf);
		abbr_offs[i] = (uint8_t)abbr_len;
		memcpy(abbr_buf + abbr_len, spec->types[i].abbr, n);
		abbr_len += n;
	}

	size_t tcnt = is_v2 ? spec->trans_cnt : (spec->version == '\0' ? spec->trans_cnt : 0);
	size_t trans_sz = tcnt * (is_v2 ? 8 : 4);
	size_t need = 44 + trans_sz + tcnt + spec->type_cnt * 6 + abbr_len;
	TZ_CHECK(pos + need <= cap);

	unsigned char *hdr = out + pos;
	memset(hdr, 0, 44);
	memcpy(hdr, "TZif", 4);
	hdr[4] = spec->version;
	put_be32(hdr + 32, (uint32_t)tcnt);
	put_be32(hdr + 36, (uint32_t)spec->type_cnt);
	put_be32(hdr + 40, (uint32_t)abbr_len);
	pos += 44;

	for (size_t i = 0; i < tcnt; i++) {
		if (is_v2) {
			put_be64(out + pos, (uint64_t)spec->trans[i]);
			pos += 8;
		} else {
			put_be32(out + pos, (uint32_t)(int32_t)spec->trans[i]);
			pos += 4;
		}
	}
	for (size_t i = 0; i < tcnt; i++) {
		out[pos++] = spec->indices[i];
	}
	for (size_t i = 0; i < spec->type_cnt; i++) {
		put_be32(out + pos, (uint32_t)spec->types[i].utoff);
		out[pos + 4] = spec->types[i].isdst;
		out[pos + 5] = abbr_offs[i];
		pos += 6;
	}
	memcpy(out + pos, abbr_buf, abbr_len);
	pos += abbr_len;
	return pos;
}

static size_t build_tzif_bytes(unsigned char *out, size_t cap, const struct tz_build_spec *spec)
{
	size_t pos = append_tzif_block(out, 0, cap, spec, 0);
	if (spec->version == '\0') return pos;

	pos = append_tzif_block(out, pos, cap, spec, 1);
	if (!spec->footer) return pos;

	size_t flen = strlen(spec->footer);
	TZ_CHECK(pos + flen + 2 <= cap);
	out[pos++] = '\n';
	if (flen) {
		memcpy(out + pos, spec->footer, flen);
		pos += flen;
	}
	out[pos++] = '\n';
	return pos;
}

static void write_file_bytes(const char *path, const unsigned char *data, size_t len)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	TZ_CHECK(fd >= 0);
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, data + off, len - off);
		TZ_CHECK(n > 0);
		off += (size_t)n;
	}
	TZ_CHECK(close(fd) == 0);
}

static void write_simple_tzif(const char *path, int32_t utoff, uint8_t isdst,
                              const char *abbr, const char *footer)
{
	struct tz_tt_spec tt = { utoff, isdst, abbr };
	struct tz_build_spec spec = {
		.version = '2',
		.trans_cnt = 0,
		.type_cnt = 1,
		.types = &tt,
		.footer = footer,
	};
	unsigned char buf[4096];
	size_t len = build_tzif_bytes(buf, sizeof buf, &spec);
	write_file_bytes(path, buf, len);
}

#endif
