#ifndef LT_SAMPLE_H
#define LT_SAMPLE_H

#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_sample_point {
    int64_t time_ms;
    double value;
} lt_sample_point_t;

typedef struct lt_sample lt_sample_t;

LT_API int lt_sample_new(size_t capacity, lt_sample_t **out_sample);
LT_API void lt_sample_free(lt_sample_t *sample);
LT_API void lt_sample_clear(lt_sample_t *sample);
LT_API size_t lt_sample_count(const lt_sample_t *sample);
LT_API size_t lt_sample_capacity(const lt_sample_t *sample);
LT_API int lt_sample_add(lt_sample_t *sample, int64_t time_ms, double value);
LT_API int lt_sample_get(const lt_sample_t *sample, size_t index, lt_sample_point_t *out_point);
LT_API int lt_sample_latest(const lt_sample_t *sample, lt_sample_point_t *out_point);
LT_API int lt_sample_stats(const lt_sample_t *sample, double *out_min, double *out_max, double *out_avg);
LT_API int lt_sample_counter_delta(uint64_t previous, uint64_t current, uint64_t *out_delta);
LT_API int lt_sample_rate(uint64_t previous, uint64_t current, int64_t previous_ms,
                          int64_t current_ms, double *out_rate_per_sec);

#ifdef __cplusplus
}
#endif

#endif
