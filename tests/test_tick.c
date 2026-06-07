#include <tools/tick.h>

#include <errno.h>
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    lt_tick_t tick;

    CHECK(lt_tick_init(&tick, 30u, 3u, 1000) == 0);
    CHECK(lt_tick_interval_ms(&tick) == 33u);
    CHECK(lt_tick_poll(&tick, 1032) == 0u);
    CHECK(lt_tick_poll(&tick, 1033) == 1u);
    CHECK(lt_tick_count(&tick) == 1u);
    CHECK(lt_tick_poll(&tick, 1132) == 3u);
    CHECK(lt_tick_count(&tick) == 4u);
    CHECK(lt_tick_next_ms(&tick) == 1165);
    CHECK(lt_tick_poll(&tick, 2000) == 3u);
    CHECK(lt_tick_next_ms(&tick) == 2033);
    CHECK(lt_tick_init(&tick, 0u, 1u, 0) == -EINVAL);
    return 0;
}
