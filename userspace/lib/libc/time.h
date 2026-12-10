#ifndef KYRO_TIME_H
#define KYRO_TIME_H
#include <stdint.h>
#include <stddef.h>

typedef int64_t time_t;
struct tm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year;
    int tm_wday, tm_yday, tm_isdst;
};
time_t time(time_t *out);
struct tm *gmtime_r(const time_t *seconds, struct tm *result);
struct tm *gmtime(const time_t *seconds);
#endif
