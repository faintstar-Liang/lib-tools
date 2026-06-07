#include <tools/rate.h>

#include <errno.h>
#include <stddef.h>

int lt_rate_init(lt_rate_t *rate, double capacity, double refill_per_sec, int64_t now_ms)
{
    if (rate == NULL || capacity <= 0.0 || refill_per_sec < 0.0) {
        return -EINVAL;
    }
    rate->capacity = capacity;
    rate->tokens = capacity;
    rate->refill_per_sec = refill_per_sec;
    rate->last_ms = now_ms;
    return 0;
}

void lt_rate_refill(lt_rate_t *rate, int64_t now_ms)
{
    double delta;

    if (rate == NULL || now_ms <= rate->last_ms) {
        return;
    }
    delta = (double)(now_ms - rate->last_ms) * rate->refill_per_sec / 1000.0;
    rate->tokens += delta;
    if (rate->tokens > rate->capacity) {
        rate->tokens = rate->capacity;
    }
    rate->last_ms = now_ms;
}

int lt_rate_allow(lt_rate_t *rate, double cost, int64_t now_ms)
{
    if (rate == NULL || cost <= 0.0 || cost > rate->capacity) {
        return -EINVAL;
    }
    lt_rate_refill(rate, now_ms);
    if (rate->tokens < cost) {
        return -EAGAIN;
    }
    rate->tokens -= cost;
    return 0;
}

double lt_rate_tokens(const lt_rate_t *rate)
{
    return rate == NULL ? 0.0 : rate->tokens;
}
