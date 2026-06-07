#include "af_core.h"

#include <tools/domain.h>
#include <tools/dns.h>
#include <tools/json.h>
#include <tools/time.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void af_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst != NULL && dst_size > 0u) {
        (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
    }
}

void af_config_defaults(af_config_t *config)
{
    if (config != NULL) {
        memset(config, 0, sizeof(*config));
        af_copy(config->null_ipv4, sizeof(config->null_ipv4), "0.0.0.0");
        af_copy(config->null_ipv6, sizeof(config->null_ipv6), "::");
        config->block_mode = AF_BLOCK_NULL_IP;
        config->max_rules = 65536u;
        config->max_log = AF_MAX_QUERY_LOG;
        config->max_lists = AF_MAX_LISTS;
        config->block_ttl = 60u;
    }
}

int af_core_init(af_core_t *core, const af_config_t *config)
{
    int rc;

    if (core == NULL) {
        return -EINVAL;
    }
    memset(core, 0, sizeof(*core));
    af_config_defaults(&core->config);
    if (config != NULL) {
        core->config = *config;
        if (core->config.max_rules == 0u) {
            core->config.max_rules = 65536u;
        }
        if (core->config.max_log == 0u || core->config.max_log > AF_MAX_QUERY_LOG) {
            core->config.max_log = AF_MAX_QUERY_LOG;
        }
        if (core->config.max_lists == 0u || core->config.max_lists > AF_MAX_LISTS) {
            core->config.max_lists = AF_MAX_LISTS;
        }
    }
    rc = lt_filter_new(core->config.max_rules, &core->filter);
    if (rc != 0) {
        return rc;
    }
    core->started_ms = lt_time_wall_ms();
    return 0;
}

void af_core_free(af_core_t *core)
{
    if (core != NULL) {
        lt_filter_free(core->filter);
        memset(core, 0, sizeof(*core));
    }
}

int af_core_add_rule(af_core_t *core, const char *rule, const char *source)
{
    if (core == NULL || core->filter == NULL) {
        return -EINVAL;
    }
    return lt_filter_add_rule(core->filter, rule, source);
}

int af_core_add_rules_buffer(af_core_t *core, const char *text, const char *source)
{
    if (core == NULL || core->filter == NULL) {
        return -EINVAL;
    }
    return lt_filter_add_buffer(core->filter, text, source);
}

void af_core_clear_rules(af_core_t *core)
{
    if (core != NULL && core->filter != NULL) {
        lt_filter_clear(core->filter);
    }
}

int af_core_add_list(af_core_t *core, const char *name, const char *url, bool enabled)
{
    af_list_t *list;

    if (core == NULL || url == NULL || url[0] == '\0') {
        return -EINVAL;
    }
    if (core->list_count >= core->config.max_lists) {
        return -ENOSPC;
    }
    list = &core->lists[core->list_count++];
    memset(list, 0, sizeof(*list));
    list->used = true;
    list->enabled = enabled;
    af_copy(list->name, sizeof(list->name), name != NULL && name[0] != '\0' ? name : "list");
    af_copy(list->url, sizeof(list->url), url);
    af_copy(list->status, sizeof(list->status), "pending");
    return 0;
}

af_decision_t af_core_match(af_core_t *core, const char *domain, af_match_t *out_match)
{
    lt_filter_result_t result;
    lt_filter_action_t action;

    if (out_match != NULL) {
        memset(out_match, 0, sizeof(*out_match));
        (void)lt_domain_normalize(domain, out_match->normalized, sizeof(out_match->normalized));
    }
    if (core == NULL || core->filter == NULL || domain == NULL) {
        return AF_DECISION_FORWARD;
    }
    action = lt_filter_match(core->filter, domain, &result);
    if (out_match != NULL && action != LT_FILTER_NONE) {
        af_copy(out_match->rule, sizeof(out_match->rule), result.rule);
        af_copy(out_match->source, sizeof(out_match->source), result.source);
    }
    if (action == LT_FILTER_ALLOW) {
        return AF_DECISION_ALLOW;
    }
    if (action == LT_FILTER_BLOCK) {
        return AF_DECISION_BLOCK;
    }
    return AF_DECISION_FORWARD;
}

const char *af_decision_name(af_decision_t decision)
{
    switch (decision) {
    case AF_DECISION_FORWARD:
        return "forward";
    case AF_DECISION_BLOCK:
        return "block";
    case AF_DECISION_ALLOW:
        return "allow";
    case AF_DECISION_CACHE:
        return "cache";
    case AF_DECISION_ERROR:
        return "error";
    default:
        return "unknown";
    }
}

void af_core_log_query(af_core_t *core, const char *client, const char *domain, uint16_t qtype,
                       af_decision_t decision, const char *rule, const char *source,
                       int rcode, int latency_ms)
{
    af_query_log_t *log;
    size_t max_log;

    if (core == NULL) {
        return;
    }
    max_log = core->config.max_log == 0u || core->config.max_log > AF_MAX_QUERY_LOG ?
        AF_MAX_QUERY_LOG : core->config.max_log;
    log = &core->logs[core->log_next % max_log];
    memset(log, 0, sizeof(*log));
    log->id = ++core->log_sequence;
    log->time_ms = lt_time_wall_ms();
    af_copy(log->client, sizeof(log->client), client);
    af_copy(log->domain, sizeof(log->domain), domain);
    log->qtype = qtype;
    log->decision = decision;
    af_copy(log->rule, sizeof(log->rule), rule);
    af_copy(log->source, sizeof(log->source), source);
    log->rcode = rcode;
    log->latency_ms = latency_ms;
    core->log_next = (core->log_next + 1u) % max_log;
    if (core->log_count < max_log) {
        core->log_count++;
    }
    core->queries++;
    if (decision == AF_DECISION_BLOCK) {
        core->blocked++;
    } else if (decision == AF_DECISION_ALLOW) {
        core->allowed++;
    } else if (decision == AF_DECISION_CACHE) {
        core->cache_hits++;
    } else if (decision == AF_DECISION_ERROR) {
        core->upstream_errors++;
    } else {
        core->forwarded++;
    }
}

static int af_append_capabilities(lt_buf_t *out)
{
    return lt_buf_append_cstr(out,
        "[\"dns-udp\",\"dns-tcp\",\"dns-sinkhole\",\"blocklists\","
        "\"query-log\",\"web-ui\",\"websocket\",\"nft-redirect\"]");
}

int af_core_health_json(const af_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", "adfilterd", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "version", AF_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "started_ms", core->started_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "queries", (int64_t)core->queries, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"capabilities\":");
    rc = rc != 0 ? rc : af_append_capabilities(out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int af_core_stats_json(const af_core_t *core, lt_buf_t *out)
{
    lt_filter_stats_t stats;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    lt_filter_stats(core->filter, &stats);
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "queries", (int64_t)core->queries, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "blocked", (int64_t)core->blocked, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "allowed", (int64_t)core->allowed, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "forwarded", (int64_t)core->forwarded, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "cache_hits", (int64_t)core->cache_hits, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "upstream_errors", (int64_t)core->upstream_errors, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"rules\":{");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "total", (int64_t)stats.rules, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "block", (int64_t)stats.blocked_rules, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "allow", (int64_t)stats.allow_rules, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "unsupported", (int64_t)stats.unsupported, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "duplicates", (int64_t)stats.duplicates, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}}");
    return rc;
}

int af_core_rules_json(const af_core_t *core, lt_buf_t *out)
{
    lt_filter_stats_t stats;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    lt_filter_stats(core->filter, &stats);
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "total", (int64_t)stats.rules, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "block", (int64_t)stats.blocked_rules, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "allow", (int64_t)stats.allow_rules, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "unsupported", (int64_t)stats.unsupported, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "duplicates", (int64_t)stats.duplicates, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int af_core_lists_json(const af_core_t *core, lt_buf_t *out)
{
    size_t i;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"lists\":[");
    for (i = 0u; rc == 0 && i < core->list_count; i++) {
        const af_list_t *list = &core->lists[i];
        rc = i == 0u ? rc : lt_buf_append_cstr(out, ",");
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", list->name, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "url", list->url, true);
        rc = rc != 0 ? rc : lt_json_append_key_bool(out, "enabled", list->enabled, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "status", list->status, true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "updated_ms", list->updated_ms, true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "rules_before", (int64_t)list->rules_before, true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "rules_after", (int64_t)list->rules_after, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

static int af_append_log_json(lt_buf_t *out, const af_query_log_t *log)
{
    int rc = lt_buf_append_cstr(out, "{");

    rc = rc != 0 ? rc : lt_json_append_key_int(out, "id", (int64_t)log->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "time_ms", log->time_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "client", log->client, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "domain", log->domain, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "qtype", lt_dns_type_name(log->qtype), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "decision", af_decision_name(log->decision), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "rule", log->rule, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "source", log->source, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "rcode", log->rcode, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "latency_ms", log->latency_ms, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int af_core_query_log_json(const af_core_t *core, size_t limit, lt_buf_t *out)
{
    size_t max_log;
    size_t count;
    size_t i;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    max_log = core->config.max_log == 0u || core->config.max_log > AF_MAX_QUERY_LOG ?
        AF_MAX_QUERY_LOG : core->config.max_log;
    count = core->log_count;
    if (limit == 0u || limit > count) {
        limit = count;
    }
    rc = lt_buf_append_cstr(out, "{\"queries\":[");
    for (i = 0u; rc == 0 && i < limit; i++) {
        size_t pos = (core->log_next + max_log - 1u - i) % max_log;
        rc = i == 0u ? rc : lt_buf_append_cstr(out, ",");
        rc = rc != 0 ? rc : af_append_log_json(out, &core->logs[pos]);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int af_core_snapshot_json(const af_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", "adfilterd", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "version", AF_VERSION, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"stats\":");
    rc = rc != 0 ? rc : af_core_stats_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"lists\":");
    rc = rc != 0 ? rc : af_core_lists_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"query_log\":");
    rc = rc != 0 ? rc : af_core_query_log_json(core, 24u, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}
