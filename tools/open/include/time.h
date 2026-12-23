#ifndef _QO_TIME_H
#define _QO_TIME_H
#include "_qnx_open.h"
struct timespec { time_t tv_sec; long tv_nsec; };      /* [std; 8 bytes] */
struct tm {                       /* [doc] QNX adds tm_gmtoff/tm_zone; only used via pointers to libc */
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
    long tm_gmtoff; const char *tm_zone;
};
#define CLOCK_REALTIME 0          /* [V:libc nanosleep -> timer_timeout(0)] */
#define CLOCK_MONOTONIC 2         /* [doc; car io-media-margi calls clock_gettime(2) everywhere] */
#define CLOCKS_PER_SEC 1000
__QBEGIN
time_t time(time_t *);
int clock_gettime(clockid_t, struct timespec *);
int clock_getres(clockid_t, struct timespec *);
int nanosleep(const struct timespec *, struct timespec *);
struct tm *gmtime_r(const time_t *, struct tm *);
struct tm *localtime_r(const time_t *, struct tm *);
struct tm *gmtime(const time_t *);
struct tm *localtime(const time_t *);
time_t mktime(struct tm *);
clock_t clock(void);
size_t strftime(char *, size_t, const char *, const struct tm *);
__QEND
#endif
