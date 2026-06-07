#ifndef LT_PRNG_H
#define LT_PRNG_H

#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_prng {
    uint64_t state;
} lt_prng_t;

LT_API void lt_prng_seed(lt_prng_t *prng, uint64_t seed);
LT_API uint32_t lt_prng_u32(lt_prng_t *prng);
LT_API int lt_prng_range(lt_prng_t *prng, uint32_t min_value, uint32_t max_value, uint32_t *out_value);
LT_API int lt_prng_float01(lt_prng_t *prng, double *out_value);

#ifdef __cplusplus
}
#endif

#endif
