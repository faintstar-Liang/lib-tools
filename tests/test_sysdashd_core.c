#include "sd_core.h"

#include <tools/json.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

#ifdef __linux__
int main(void)
{
    sd_config_t config;
    sd_core_t core;
    lt_buf_t *buf = NULL;
    char value[128];
    int rc;

    sd_config_defaults(&config);
    config.history_seconds = 10u;
    config.top_n = 8u;
    CHECK(sd_core_init(&core, &config) == 0);
    CHECK(sd_core_sample(&core) == 0);
    CHECK(core.snapshot.time_ms > 0);
    CHECK(core.snapshot.cpu_count > 0u || core.snapshot.cpu.user > 0u);
    CHECK(core.snapshot.mem.mem_total_kb > 0u);

    CHECK(lt_buf_new(262144u, &buf) == 0);
    CHECK(sd_core_snapshot_json(&core, buf) == 0);
    CHECK(lt_json_get_string(lt_buf_data(buf), "name", value, sizeof(value)) == 0);
    CHECK(strcmp(value, "sysdashd") == 0);
    CHECK(strstr(lt_buf_data(buf), "\"overview\"") != NULL);
    CHECK(strstr(lt_buf_data(buf), "\"processes\"") != NULL);

    lt_buf_clear(buf);
    CHECK(sd_core_processes_json(&core, LT_PROC_SORT_MEM, 5u, buf) == 0);
    CHECK(strstr(lt_buf_data(buf), "\"sort\":\"mem\"") != NULL);

    lt_buf_clear(buf);
    CHECK(sd_core_alerts_json(&core, buf) == 0);
    CHECK(strstr(lt_buf_data(buf), "\"alerts\"") != NULL);

    lt_buf_clear(buf);
    CHECK(sd_core_history_json(&core, "cpu_pct", "", 10u, buf) == 0);
    CHECK(strstr(lt_buf_data(buf), "\"points\"") != NULL);
    CHECK(sd_core_history_json(&core, "unknown", "", 10u, buf) == -EINVAL);

    lt_buf_clear(buf);
    CHECK(sd_core_metrics_text(&core, buf) == 0);
    CHECK(strstr(lt_buf_data(buf), "sysdash_cpu_usage_pct") != NULL);
    CHECK(strstr(lt_buf_data(buf), "sysdash_memory_used_pct") != NULL);

    lt_buf_clear(buf);
    rc = sd_core_process_json(&core, -1, buf);
    CHECK(rc == -22);

    lt_buf_free(buf);
    sd_core_free(&core);
    return 0;
}
#else
/* sysdashd/netdashd sample() drives Linux /proc collectors that
 * return -ENOTSUP off Linux; skip the fixture-driven sample tests.
 * The JSON serializers and config defaults remain unit-tested on Linux. */
int main(void)
{
    return 77;
}
#endif
