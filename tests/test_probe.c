#include <tools/probe.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    lt_probe_result_t result;
    lt_probe_history_t history;
    lt_buf_t *json = NULL;

    CHECK(lt_probe_result_init(&result, "tcp", "127.0.0.1:80") == 0);
    CHECK(strlen(result.id) == 16u);
    CHECK(strcmp(result.status, "running") == 0);
    CHECK(lt_probe_result_set_json(&result, "{\"ok\":true}") == 0);
    CHECK(lt_probe_result_finish(&result, "done", 0, "") == 0);
    lt_probe_history_init(&history);
    CHECK(lt_probe_history_add(&history, &result) == 0);
    CHECK(lt_probe_history_find(&history, result.id) != NULL);
    CHECK(lt_buf_new(1024u, &json) == 0);
    CHECK(lt_probe_result_json(&result, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"type\":\"tcp\"") != NULL);
    lt_buf_clear(json);
    CHECK(lt_probe_history_json(&history, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"probes\"") != NULL);
    lt_buf_free(json);
    return 0;
}
