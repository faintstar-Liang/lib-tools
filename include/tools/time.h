#ifndef LT_TIME_H
#define LT_TIME_H

#include <stdint.h>
#include <stddef.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API int64_t lt_time_monotonic_ms(void);
LT_API int64_t lt_time_wall_ms(void);
LT_API int lt_time_format_iso8601_ms(int64_t wall_ms, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif
