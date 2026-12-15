/* time.h for the CE 2.0 build: the types only, the clock is pm_plat_time. */
#ifndef PM_TIME_H
#define PM_TIME_H

#ifndef _TIME_T_DEFINED
typedef long time_t;
#define _TIME_T_DEFINED
#endif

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
