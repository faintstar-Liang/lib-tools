#include <tools/prng.h>

#include <errno.h>
#include <stddef.h>

static uint64_t lt_prng_next64(lt_prng_t *prng)
{
    uint64_t x = prng->state;

    x ^= x >> 12u;
    x ^= x << 25u;
    x ^= x >> 27u;
    prng->state = x;
    return x * 2685821657736338717ULL;
}

void lt_prng_seed(lt_prng_t *prng, uint64_t seed)
{
    if (prng == NULL) {
        return;
    }
    prng->state = seed == 0u ? 0x9e3779b97f4a7c15ULL : seed;
}

uint32_t lt_prng_u32(lt_prng_t *prng)
{
    if (prng == NULL) {
        return 0u;
    }
    if (prng->state == 0u) {
        lt_prng_seed(prng, 0u);
    }
    return (uint32_t)(lt_prng_next64(prng) >> 32u);
}

int lt_prng_range(lt_prng_t *prng, uint32_t min_value, uint32_t max_value, uint32_t *out_value)
{
    uint32_t span;
    uint32_t limit;
    uint32_t value;

    if (prng == NULL || out_value == NULL || min_value >= max_value) {
        return -EINVAL;
    }
    span = max_value - min_value;
    limit = UINT32_MAX - (UINT32_MAX % span);
    do {
        value = lt_prng_u32(prng);
    } while (value >= limit);
    *out_value = min_value + (value % span);
    return 0;
}

int lt_prng_float01(lt_prng_t *prng, double *out_value)
{
    if (prng == NULL || out_value == NULL) {
        return -EINVAL;
    }
    *out_value = (double)lt_prng_u32(prng) / 4294967296.0;
    return 0;
}
