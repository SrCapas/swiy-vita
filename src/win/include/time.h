/* time.h - Windows x64 layer: + timegm, gmtime_r, localtime_r, a sub-millisecond nanosleep */
#ifndef WIN_TIME_H
#define WIN_TIME_H
#include_next <time.h>
time_t win_timegm(struct tm *tm);
struct tm *win_gmtime_r(const time_t *t, struct tm *tm);
struct tm *win_localtime_r(const time_t *t, struct tm *tm);
int win_nanosleep(const struct timespec *ts, struct timespec *left);
#define timegm win_timegm
#define gmtime_r win_gmtime_r
#define localtime_r win_localtime_r
#define nanosleep win_nanosleep
#endif
