#include <tools/sample.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct lt_sample {
    lt_sample_point_t *points;
    size_t capacity;
    size_t count;
    size_t start;
};

int lt_sample_new(size_t capacity, lt_sample_t **out_sample)
{
    lt_sample_t *sample;

    if (out_sample == NULL || capacity == 0u) {
        return -EINVAL;
    }
    sample = (lt_sample_t *)calloc(1u, sizeof(*sample));
    if (sample == NULL) {
        return -ENOMEM;
    }
    sample->points = (lt_sample_point_t *)calloc(capacity, sizeof(sample->points[0]));
    if (sample->points == NULL) {
        free(sample);
        return -ENOMEM;
    }
    sample->capacity = capacity;
    *out_sample = sample;
    return 0;
}

void lt_sample_free(lt_sample_t *sample)
{
    if (sample == NULL) {
        return;
    }
    free(sample->points);
    free(sample);
}

void lt_sample_clear(lt_sample_t *sample)
{
    if (sample == NULL) {
        return;
    }
    sample->count = 0u;
    sample->start = 0u;
}

size_t lt_sample_count(const lt_sample_t *sample)
{
    return sample == NULL ? 0u : sample->count;
}

size_t lt_sample_capacity(const lt_sample_t *sample)
{
    return sample == NULL ? 0u : sample->capacity;
}

int lt_sample_add(lt_sample_t *sample, int64_t time_ms, double value)
{
    size_t index;

    if (sample == NULL) {
        return -EINVAL;
    }
    if (sample->count < sample->capacity) {
        index = (sample->start + sample->count) % sample->capacity;
        sample->count++;
    } else {
        index = sample->start;
        sample->start = (sample->start + 1u) % sample->capacity;
    }
    sample->points[index].time_ms = time_ms;
    sample->points[index].value = value;
    return 0;
}

int lt_sample_get(const lt_sample_t *sample, size_t index, lt_sample_point_t *out_point)
{
    size_t real;

    if (sample == NULL || out_point == NULL || index >= sample->count) {
        return -EINVAL;
    }
    real = (sample->start + index) % sample->capacity;
    *out_point = sample->points[real];
    return 0;
}

int lt_sample_latest(const lt_sample_t *sample, lt_sample_point_t *out_point)
{
    if (sample == NULL || out_point == NULL || sample->count == 0u) {
        return -EINVAL;
    }
    return lt_sample_get(sample, sample->count - 1u, out_point);
}

int lt_sample_stats(const lt_sample_t *sample, double *out_min, double *out_max, double *out_avg)
{
    size_t i;
    double minv;
    double maxv;
    double sum = 0.0;

    if (sample == NULL || sample->count == 0u) {
        return -EINVAL;
    }
    minv = sample->points[sample->start].value;
    maxv = minv;
    for (i = 0u; i < sample->count; i++) {
        lt_sample_point_t point;
        (void)lt_sample_get(sample, i, &point);
        if (point.value < minv) {
            minv = point.value;
        }
        if (point.value > maxv) {
            maxv = point.value;
        }
        sum += point.value;
    }
    if (out_min != NULL) {
        *out_min = minv;
    }
    if (out_max != NULL) {
        *out_max = maxv;
    }
    if (out_avg != NULL) {
        *out_avg = sum / (double)sample->count;
    }
    return 0;
}

int lt_sample_counter_delta(uint64_t previous, uint64_t current, uint64_t *out_delta)
{
    if (out_delta == NULL) {
        return -EINVAL;
    }
    *out_delta = current >= previous ? current - previous : 0u;
    return 0;
}

int lt_sample_rate(uint64_t previous, uint64_t current, int64_t previous_ms,
                   int64_t current_ms, double *out_rate_per_sec)
{
    uint64_t delta;

    if (out_rate_per_sec == NULL || current_ms <= previous_ms) {
        return -EINVAL;
    }
    (void)lt_sample_counter_delta(previous, current, &delta);
    *out_rate_per_sec = (double)delta * 1000.0 / (double)(current_ms - previous_ms);
    return 0;
}
