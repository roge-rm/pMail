/* time.h for the ARM blob: the types only, the clock is pm_plat_time. */
#ifndef PM_TIME_H
#define PM_TIME_H

typedef long time_t;

struct tm {
	int tm_sec;
	int tm_min;
	int tm_hour;
	int tm_mday;
	int tm_mon;
	int tm_year;
	int tm_wday;
	int tm_yday;
	int tm_isdst;
};

#endif
