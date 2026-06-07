#ifndef LT_RATE_H
#define LT_RATE_H

#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_rate {
    double capacity;
    double tokens;
    double refill_per_sec;
    int64_t last_ms;
} lt_rate_t;

LT_API int lt_rate_init(lt_rate_t *rate, double capacity, double refill_per_sec, int64_t now_ms);
LT_API void lt_rate_refill(lt_rate_t *rate, int64_t now_ms);
LT_API int lt_rate_allow(lt_rate_t *rate, double cost, int64_t now_ms);
LT_API double lt_rate_tokens(const lt_rate_t *rate);

#ifdef __cplusplus
}
#endif

#endif
