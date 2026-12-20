#include "time_impl.h"
#include <errno.h>
#include <stdint.h>

time_t mktime(struct tm *tm)
{
	struct tm new;
	int64_t opp;
	long long t = __tm_to_secs(tm);
	struct tz_snapshot *snap = __tz_acquire_snapshot();

	__secs_to_zone_snap(snap, t, 1, &new.tm_isdst, &new.__tm_gmtoff, &opp, &new.__tm_zone);

	if (tm->tm_isdst >= 0 && (tm->tm_isdst > 0) != (new.tm_isdst > 0))
		t -= opp - (int64_t)new.__tm_gmtoff;

	t -= (int64_t)new.__tm_gmtoff;
	if ((time_t)t != t) {
		__tz_release_snapshot(snap);
		errno = EOVERFLOW;
		return -1;
	}

	__secs_to_zone_snap(snap, t, 0, &new.tm_isdst, &new.__tm_gmtoff, &opp, &new.__tm_zone);
	__tz_release_snapshot(snap);

	if (__secs_to_tm(t + (long long)new.__tm_gmtoff, &new) < 0) {
		errno = EOVERFLOW;
		return -1;
	}

	*tm = new;
	return t;
}
