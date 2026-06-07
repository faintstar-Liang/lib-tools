#include <tools/sample.h>

#include <errno.h>
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    lt_sample_t *sample = NULL;
    lt_sample_point_t point;
    double minv;
    double maxv;
    double avg;
    uint64_t delta;
    double rate;

    CHECK(lt_sample_new(3u, &sample) == 0);
    CHECK(lt_sample_add(sample, 1000, 1.0) == 0);
    CHECK(lt_sample_add(sample, 2000, 3.0) == 0);
    CHECK(lt_sample_add(sample, 3000, 5.0) == 0);
    CHECK(lt_sample_add(sample, 4000, 7.0) == 0);
    CHECK(lt_sample_count(sample) == 3u);
    CHECK(lt_sample_get(sample, 0u, &point) == 0);
    CHECK(point.time_ms == 2000 && point.value == 3.0);
    CHECK(lt_sample_latest(sample, &point) == 0);
    CHECK(point.time_ms == 4000 && point.value == 7.0);
    CHECK(lt_sample_stats(sample, &minv, &maxv, &avg) == 0);
    CHECK(minv == 3.0 && maxv == 7.0 && avg == 5.0);
    CHECK(lt_sample_counter_delta(10u, 25u, &delta) == 0 && delta == 15u);
    CHECK(lt_sample_counter_delta(25u, 10u, &delta) == 0 && delta == 0u);
    CHECK(lt_sample_rate(100u, 300u, 1000, 2000, &rate) == 0 && rate == 200.0);
    CHECK(lt_sample_rate(100u, 300u, 2000, 2000, &rate) == -EINVAL);
    lt_sample_free(sample);
    return 0;
}
