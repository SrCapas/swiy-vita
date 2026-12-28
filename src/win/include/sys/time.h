/* sys/time.h - Windows x64 layer: + setitimer(ITIMER_REAL), utimes */
#ifndef WIN_SYS_TIME_H
#define WIN_SYS_TIME_H
#include_next <sys/time.h>
#ifndef ITIMER_REAL
#define ITIMER_REAL 0
struct itimerval { struct timeval it_interval, it_value; };
#endif
int setitimer(int which, const struct itimerval *it, struct itimerval *old);
int utimes(const char *path, const struct timeval tv[2]);
#endif
