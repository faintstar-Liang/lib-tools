#ifndef LT_TICK_H
#define LT_TICK_H

#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_tick {
    uint32_t interval_ms;
    uint32_t max_catchup;
    int64_t next_ms;
    uint64_t tick_count;
} lt_tick_t;

LT_API int lt_tick_init(lt_tick_t *tick, uint32_t hz, uint32_t max_catchup, int64_t start_ms);
LT_API uint32_t lt_tick_poll(lt_tick_t *tick, int64_t now_ms);
LT_API int64_t lt_tick_next_ms(const lt_tick_t *tick);
LT_API uint64_t lt_tick_count(const lt_tick_t *tick);
LT_API uint32_t lt_tick_interval_ms(const lt_tick_t *tick);

#ifdef __cplusplus
}
#endif

#endif
