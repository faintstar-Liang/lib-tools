#ifndef NP_CORE_H
#define NP_CORE_H

#include <stdbool.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/probe.h>

#define NP_VERSION "0.1.0"
#define NP_DEFAULT_TIMEOUT_MS 3000u
#define NP_DEFAULT_COUNT 3u
#define NP_DEFAULT_CONCURRENCY 128u
#define NP_MAX_COUNT 1000u
#define NP_MAX_SCAN_HOSTS 4096u
#define NP_MAX_SCAN_PORTS 1024u

typedef struct np_config {
    uint32_t timeout_ms;
    uint32_t count;
    uint32_t concurrency;
    char dns_server[128];
} np_config_t;

typedef struct np_core {
    np_config_t config;
    lt_probe_history_t history;
    uint64_t started_ms;
} np_core_t;

void np_config_defaults(np_config_t *config);
int np_core_init(np_core_t *core, const np_config_t *config);
void np_core_free(np_core_t *core);
int np_core_run_probe(np_core_t *core, const char *type, const char *target,
                      const char *options_json, lt_probe_result_t *out_result);
int np_core_health_json(const np_core_t *core, lt_buf_t *out);
int np_core_capabilities_json(lt_buf_t *out);
int np_core_presets_json(lt_buf_t *out);
int np_core_history_json(const np_core_t *core, lt_buf_t *out);
const lt_probe_result_t *np_core_find_result(const np_core_t *core, const char *id);

#endif
