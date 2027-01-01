#include <stddef.h>
#include <stdint.h>
#include <time.h>

struct tz_snapshot;

hidden int __days_in_month(int, int);
hidden int __month_to_secs(int, int);
hidden long long __year_to_secs(long long, int *);
hidden long long __tm_to_secs(const struct tm *);
hidden size_t __tm_to_tzname_r(const struct tm *, char *, size_t);
hidden int __tzname_to_isdst(const char *restrict *);
hidden int __secs_to_tm(long long, struct tm *);
hidden struct tz_snapshot *__tz_acquire_snapshot(void);
hidden void __tz_release_snapshot(struct tz_snapshot *);
#ifdef __wasilibc_unmodified_upstream // type of __tm_gmtoff
hidden void __secs_to_zone(long long, int, int *, long *, long *, const char **);
#else
hidden void __secs_to_zone(long long, int, int *, int *, int64_t *, const char **);
hidden void __secs_to_zone_snap(const struct tz_snapshot *, long long, int, int *, int *, int64_t *, const char **);
#endif
hidden const char *__strftime_fmt_1(char (*)[100], size_t *, int, const struct tm *, locale_t, int);
#ifndef __wasilibc_unmodified_upstream
/* The length __strftime_fmt_1 gives for a letter it doesn't know. */
#define STRFTIME_UNKNOWN ((size_t)-1)
/* What stands between the % and the letter, with glibc's flags. */
struct strftime_field {
	int pad; /* '-', '_', '0' or 0 */
	int plus, upper, swap; /* + ^ # */
	unsigned long width;
};
hidden int __strftime_flag(struct strftime_field *, int);
hidden int __strftime_takes(int, int);
hidden int __strftime_fill(const struct strftime_field *, int);
hidden int __strftime_case(const struct strftime_field *, int, int);
#endif
extern hidden const char __utc[];
