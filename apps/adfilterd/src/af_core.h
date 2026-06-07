#ifndef AF_CORE_H
#define AF_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/filter.h>

#define AF_VERSION "0.1.0"
#define AF_MAX_QUERY_LOG 512
#define AF_MAX_LISTS 16
#define AF_MAX_CLIENTS 64

typedef enum af_block_mode {
    AF_BLOCK_NULL_IP = 0,
    AF_BLOCK_NXDOMAIN = 1,
    AF_BLOCK_REFUSED = 2
} af_block_mode_t;

typedef enum af_decision {
    AF_DECISION_FORWARD = 0,
    AF_DECISION_BLOCK = 1,
    AF_DECISION_ALLOW = 2,
    AF_DECISION_CACHE = 3,
    AF_DECISION_ERROR = 4
} af_decision_t;

typedef struct af_config {
    char upstream[128];
    char null_ipv4[64];
    char null_ipv6[64];
    af_block_mode_t block_mode;
    size_t max_rules;
    size_t max_log;
    size_t max_lists;
    uint32_t block_ttl;
} af_config_t;

typedef struct af_query_log {
    uint64_t id;
    int64_t time_ms;
    char client[64];
    char domain[256];
    uint16_t qtype;
    af_decision_t decision;
    char rule[264];
    char source[128];
    int rcode;
    int latency_ms;
} af_query_log_t;

typedef struct af_list {
    bool used;
    bool enabled;
    char name[64];
    char url[512];
    char status[128];
    int64_t updated_ms;
    size_t rules_before;
    size_t rules_after;
} af_list_t;

typedef struct af_core {
    af_config_t config;
    lt_filter_t *filter;
    af_query_log_t logs[AF_MAX_QUERY_LOG];
    size_t log_count;
    size_t log_next;
    uint64_t log_sequence;
    af_list_t lists[AF_MAX_LISTS];
    size_t list_count;
    uint64_t queries;
    uint64_t blocked;
    uint64_t allowed;
    uint64_t forwarded;
    uint64_t cache_hits;
    uint64_t upstream_errors;
    int64_t started_ms;
} af_core_t;

typedef struct af_match {
    af_decision_t decision;
    char normalized[256];
    char rule[264];
    char source[128];
} af_match_t;

void af_config_defaults(af_config_t *config);
int af_core_init(af_core_t *core, const af_config_t *config);
void af_core_free(af_core_t *core);
int af_core_add_rule(af_core_t *core, const char *rule, const char *source);
int af_core_add_rules_buffer(af_core_t *core, const char *text, const char *source);
int af_core_add_list(af_core_t *core, const char *name, const char *url, bool enabled);
void af_core_clear_rules(af_core_t *core);
af_decision_t af_core_match(af_core_t *core, const char *domain, af_match_t *out_match);
void af_core_log_query(af_core_t *core, const char *client, const char *domain, uint16_t qtype,
                       af_decision_t decision, const char *rule, const char *source,
                       int rcode, int latency_ms);
const char *af_decision_name(af_decision_t decision);
int af_core_health_json(const af_core_t *core, lt_buf_t *out);
int af_core_stats_json(const af_core_t *core, lt_buf_t *out);
int af_core_rules_json(const af_core_t *core, lt_buf_t *out);
int af_core_lists_json(const af_core_t *core, lt_buf_t *out);
int af_core_query_log_json(const af_core_t *core, size_t limit, lt_buf_t *out);
int af_core_snapshot_json(const af_core_t *core, lt_buf_t *out);

#endif
