#include <tools/tick.h>

#include <errno.h>
#include <stddef.h>

int lt_tick_init(lt_tick_t *tick, uint32_t hz, uint32_t max_catchup, int64_t start_ms)
{
    if (tick == NULL || hz == 0u || hz > 1000u) {
        return -EINVAL;
    }
    tick->interval_ms = 1000u / hz;
    if (tick->interval_ms == 0u) {
        tick->interval_ms = 1u;
    }
    tick->max_catchup = max_catchup == 0u ? 1u : max_catchup;
    tick->next_ms = start_ms + (int64_t)tick->interval_ms;
    tick->tick_count = 0u;
    return 0;
}

uint32_t lt_tick_poll(lt_tick_t *tick, int64_t now_ms)
{
    uint64_t raw_steps;
    uint32_t steps;

    if (tick == NULL || now_ms < tick->next_ms) {
        return 0u;
    }
    raw_steps = (uint64_t)((now_ms - tick->next_ms) / (int64_t)tick->interval_ms) + 1u;
    steps = raw_steps > tick->max_catchup ? tick->max_catchup : (uint32_t)raw_steps;
    tick->tick_count += steps;
    if (raw_steps > tick->max_catchup) {
        tick->next_ms = now_ms + (int64_t)tick->interval_ms;
    } else {
        tick->next_ms += (int64_t)steps * (int64_t)tick->interval_ms;
    }
    return steps;
}

int64_t lt_tick_next_ms(const lt_tick_t *tick)
{
    return tick == NULL ? 0 : tick->next_ms;
}

uint64_t lt_tick_count(const lt_tick_t *tick)
{
    return tick == NULL ? 0u : tick->tick_count;
}

uint32_t lt_tick_interval_ms(const lt_tick_t *tick)
{
    return tick == NULL ? 0u : tick->interval_ms;
}
