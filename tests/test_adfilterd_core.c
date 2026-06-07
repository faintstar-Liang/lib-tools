#include "af_core.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    af_core_t core;
    af_config_t config;
    af_match_t match;
    lt_buf_t *json = NULL;

    af_config_defaults(&config);
    config.max_rules = 32u;
    CHECK(af_core_init(&core, &config) == 0);
    CHECK(af_core_add_rule(&core, "||ads.example^", "test") == 0);
    CHECK(af_core_add_rule(&core, "@@||ok.ads.example^", "test") == 0);
    CHECK(af_core_match(&core, "x.ads.example", &match) == AF_DECISION_BLOCK);
    CHECK(strcmp(match.source, "test") == 0);
    CHECK(af_core_match(&core, "ok.ads.example", &match) == AF_DECISION_ALLOW);
    af_core_log_query(&core, "192.0.2.1", "x.ads.example", 1u, AF_DECISION_BLOCK,
                      "||ads.example", "test", 0, 3);
    CHECK(core.queries == 1u);
    CHECK(core.blocked == 1u);
    CHECK(lt_buf_new(4096u, &json) == 0);
    CHECK(af_core_snapshot_json(&core, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"adfilterd\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "x.ads.example") != NULL);
    lt_buf_free(json);
    af_core_free(&core);
    return 0;
}
