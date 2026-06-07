#include <tools/time.h>

#include <errno.h>
#include <stdio.h>
#include <time.h>

int64_t lt_time_monotonic_ms(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

int64_t lt_time_wall_ms(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

int lt_time_format_iso8601_ms(int64_t wall_ms, char *out, size_t out_size)
{
    time_t sec = (time_t)(wall_ms / 1000);
    int ms = (int)(wall_ms % 1000);
    struct tm tmv;
    size_t n;
    int rc;

    if (out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    if (ms < 0) {
        ms += 1000;
        sec--;
    }
    if (gmtime_r(&sec, &tmv) == NULL) {
        return -EINVAL;
    }
    n = strftime(out, out_size, "%Y-%m-%dT%H:%M:%S", &tmv);
    if (n == 0u) {
        return -ENOSPC;
    }
    rc = snprintf(out + n, out_size - n, ".%03dZ", ms);
    if (rc < 0 || (size_t)rc >= out_size - n) {
        return -ENOSPC;
    }
    return 0;
}
