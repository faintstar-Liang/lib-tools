#include "np_core.h"

#include <tools/compat.h>
#include <tools/addr.h>
#include <tools/base64.h>
#include <tools/connect.h>
#include <tools/dns.h>
#include <tools/hex.h>
#include <tools/http_client.h>
#include <tools/icmp.h>
#include <tools/json.h>
#include <tools/random.h>
#include <tools/tcp.h>
#include <tools/time.h>
#include <tools/tls.h>
#include <tools/trace.h>

#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct np_stats {
    uint32_t sent;
    uint32_t received;
    int64_t min_ms;
    int64_t max_ms;
    double sum_ms;
    double sum_sq_ms;
} np_stats_t;

static void np_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
}

static uint32_t np_u32_option(const char *json, const char *key, uint32_t fallback,
                              uint32_t min_value, uint32_t max_value)
{
    int64_t value = 0;

    if (json != NULL && lt_json_get_int64(json, key, &value) == 0 &&
        value >= (int64_t)min_value && value <= (int64_t)max_value) {
        return (uint32_t)value;
    }
    return fallback;
}

static uint16_t np_u16_option(const char *json, const char *key, uint16_t fallback)
{
    uint32_t value = np_u32_option(json, key, fallback, 1u, 65535u);

    return (uint16_t)value;
}

static void np_string_option(const char *json, const char *key, const char *fallback,
                             char *out, size_t out_size)
{
    if (json == NULL || lt_json_get_string(json, key, out, out_size) != 0) {
        np_copy(out, out_size, fallback);
    }
}

static bool np_bool_option(const char *json, const char *key, bool fallback)
{
    bool value = false;

    if (json != NULL && lt_json_get_bool(json, key, &value) == 0) {
        return value;
    }
    return fallback;
}

static int np_set_result_json(lt_probe_result_t *result, lt_buf_t *json)
{
    if (result == NULL || json == NULL) {
        return -EINVAL;
    }
    return lt_probe_result_set_json(result, lt_buf_data(json));
}

static int np_unavailable(lt_probe_result_t *result, const char *capability, const char *reason)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(512u, &json);

    if (rc != 0) {
        return rc;
    }
    np_copy(result->capability_status, sizeof(result->capability_status), "unavailable");
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "capability", capability, false);
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "available", false, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "reason", reason, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = np_set_result_json(result, json);
    }
    lt_buf_free(json);
    return rc;
}

void np_config_defaults(np_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->timeout_ms = NP_DEFAULT_TIMEOUT_MS;
    config->count = NP_DEFAULT_COUNT;
    config->concurrency = NP_DEFAULT_CONCURRENCY;
}

int np_core_init(np_core_t *core, const np_config_t *config)
{
    np_config_t defaults;

    if (core == NULL) {
        return -EINVAL;
    }
    memset(core, 0, sizeof(*core));
    if (config == NULL) {
        np_config_defaults(&defaults);
        core->config = defaults;
    } else {
        core->config = *config;
    }
    if (core->config.timeout_ms == 0u) {
        core->config.timeout_ms = NP_DEFAULT_TIMEOUT_MS;
    }
    if (core->config.count == 0u) {
        core->config.count = NP_DEFAULT_COUNT;
    }
    if (core->config.concurrency == 0u) {
        core->config.concurrency = NP_DEFAULT_CONCURRENCY;
    }
    lt_probe_history_init(&core->history);
    core->started_ms = (uint64_t)lt_time_wall_ms();
    return 0;
}

void np_core_free(np_core_t *core)
{
    if (core != NULL) {
        memset(core, 0, sizeof(*core));
    }
}

static void np_stats_add(np_stats_t *stats, bool ok, int64_t ms)
{
    stats->sent++;
    if (!ok) {
        return;
    }
    stats->received++;
    if (stats->received == 1u || ms < stats->min_ms) {
        stats->min_ms = ms;
    }
    if (stats->received == 1u || ms > stats->max_ms) {
        stats->max_ms = ms;
    }
    stats->sum_ms += (double)ms;
    stats->sum_sq_ms += (double)ms * (double)ms;
}

static int np_append_stats(lt_buf_t *json, const np_stats_t *stats)
{
    double avg = stats->received == 0u ? 0.0 : stats->sum_ms / (double)stats->received;
    double variance = 0.0;
    double stddev = 0.0;
    double loss = stats->sent == 0u ? 0.0 :
        ((double)(stats->sent - stats->received) * 100.0 / (double)stats->sent);
    int rc;

    if (stats->received > 0u) {
        variance = stats->sum_sq_ms / (double)stats->received - avg * avg;
        if (variance < 0.0) {
            variance = 0.0;
        }
        stddev = sqrt(variance);
    }
    rc = lt_buf_appendf(json,
        "\"stats\":{\"sent\":%u,\"received\":%u,\"loss_pct\":%.2f,"
        "\"min_ms\":%lld,\"avg_ms\":%.2f,\"max_ms\":%lld,\"stddev_ms\":%.2f}",
        stats->sent, stats->received, loss,
        (long long)(stats->received == 0u ? 0 : stats->min_ms),
        avg,
        (long long)(stats->received == 0u ? 0 : stats->max_ms),
        stddev);
    return rc;
}

static int np_run_tcp_ping(const char *target, const char *options_json,
                           uint32_t count, uint32_t timeout_ms, lt_probe_result_t *result)
{
    lt_addr_hostport_t hp;
    lt_buf_t *json = NULL;
    np_stats_t stats;
    uint16_t fallback_port;
    uint32_t i;
    int rc;

    memset(&stats, 0, sizeof(stats));
    fallback_port = np_u16_option(options_json, "port", 80u);
    rc = lt_addr_parse_hostport(target, fallback_port, &hp);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_new(4096u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{\"method\":\"tcp\",\"samples\":[");
    for (i = 0u; rc == 0 && i < count; i++) {
        lt_connect_result_t c;
        int probe_rc = lt_connect_timed(hp.host, hp.port, timeout_ms, &c);
        if (i != 0u) {
            rc = lt_buf_append_cstr(json, ",");
        }
        rc = rc != 0 ? rc : lt_buf_appendf(json,
            "{\"seq\":%u,\"ok\":%s,\"connect_ms\":%lld,\"error_code\":%d,",
            i + 1u, c.connected ? "true" : "false", (long long)c.connect_ms,
            probe_rc == 0 ? 0 : -probe_rc);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "peer", c.peer_addr, false);
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
        np_stats_add(&stats, c.connected, c.connect_ms);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "],");
    rc = rc != 0 ? rc : np_append_stats(json, &stats);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = np_set_result_json(result, json);
    }
    lt_buf_free(json);
    return rc;
}

static int np_run_ping(np_core_t *core, const char *target, const char *options_json,
                       lt_probe_result_t *result)
{
    char method[32];
    uint32_t timeout_ms = np_u32_option(options_json, "timeout_ms", core->config.timeout_ms, 1u, 600000u);
    uint32_t count = np_u32_option(options_json, "count", core->config.count, 1u, NP_MAX_COUNT);
    int64_t family_opt = 0;

    np_string_option(options_json, "method", "icmp", method, sizeof(method));
    if (strcasecmp(method, "tcp") == 0) {
        return np_run_tcp_ping(target, options_json, count, timeout_ms, result);
    }
    (void)lt_json_get_int64(options_json, "family", &family_opt);
    {
        lt_buf_t *json = NULL;
        np_stats_t stats;
        uint32_t i;
        int rc = lt_buf_new(4096u, &json);

        if (rc != 0) {
            return rc;
        }
        memset(&stats, 0, sizeof(stats));
        rc = lt_buf_append_cstr(json, "{\"method\":\"icmp\",\"samples\":[");
        for (i = 0u; rc == 0 && i < count; i++) {
            lt_icmp_result_t r;
            int probe_rc = lt_icmp_echo_once(target,
                                             family_opt == 4 ? AF_INET : (family_opt == 6 ? AF_INET6 : 0),
                                             (uint16_t)(getpid() & 0xffffu), (uint16_t)(i + 1u),
                                             56u, timeout_ms, &r);
            if (probe_rc == -EACCES) {
                lt_buf_free(json);
                return np_unavailable(result, "icmp",
                                      "raw ICMP requires root or CAP_NET_RAW; use method=tcp for fallback");
            }
            if (i != 0u) {
                rc = lt_buf_append_cstr(json, ",");
            }
            rc = rc != 0 ? rc : lt_buf_appendf(json,
                "{\"seq\":%u,\"ok\":%s,\"rtt_ms\":%lld,\"error_code\":%d,",
                i + 1u, r.received ? "true" : "false", (long long)r.rtt_ms,
                probe_rc == 0 ? 0 : -probe_rc);
            rc = rc != 0 ? rc : lt_json_append_key_string(json, "responder", r.responder, false);
            rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
            np_stats_add(&stats, r.received, r.rtt_ms);
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, "],");
        rc = rc != 0 ? rc : np_append_stats(json, &stats);
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
        if (rc == 0) {
            rc = np_set_result_json(result, json);
        }
        lt_buf_free(json);
        return rc;
    }
}

static int np_run_tcp(np_core_t *core, const char *target, const char *options_json,
                      lt_probe_result_t *result)
{
    lt_addr_hostport_t hp;
    lt_buf_t *json = NULL;
    uint32_t timeout_ms = np_u32_option(options_json, "timeout_ms", core->config.timeout_ms, 1u, 600000u);
    uint32_t count = np_u32_option(options_json, "count", 1u, 1u, NP_MAX_COUNT);
    bool banner = np_bool_option(options_json, "banner", false);
    int rc = lt_addr_parse_hostport(target, np_u16_option(options_json, "port", 80u), &hp);
    uint32_t i;

    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_new(8192u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{\"samples\":[");
    for (i = 0u; rc == 0 && i < count; i++) {
        lt_connect_result_t c;
        int probe_rc = lt_connect_timed(hp.host, hp.port, timeout_ms, &c);
        if (i != 0u) {
            rc = lt_buf_append_cstr(json, ",");
        }
        rc = rc != 0 ? rc : lt_buf_appendf(json,
            "{\"seq\":%u,\"connected\":%s,\"error_code\":%d,"
            "\"dns_ms\":%lld,\"connect_ms\":%lld,\"total_ms\":%lld,",
            i + 1u, c.connected ? "true" : "false", probe_rc == 0 ? 0 : -probe_rc,
            (long long)c.dns_ms, (long long)c.connect_ms, (long long)c.total_ms);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "local_addr", c.local_addr, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "peer_addr", c.peer_addr, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    }
    rc = rc != 0 ? rc : lt_buf_appendf(json, "],\"banner_requested\":%s}", banner ? "true" : "false");
    if (rc == 0) {
        rc = np_set_result_json(result, json);
    }
    lt_buf_free(json);
    return rc;
}

static int np_append_dns_records(lt_buf_t *json, const lt_dns_message_t *message)
{
    size_t i;
    int rc = lt_buf_append_cstr(json, "\"records\":[");

    for (i = 0u; rc == 0 && i < message->answer_count; i++) {
        const lt_dns_record_t *r = &message->answers[i];
        if (i != 0u) {
            rc = lt_buf_append_cstr(json, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "name", r->name, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "type", lt_dns_type_name(r->type), true);
        rc = rc != 0 ? rc : lt_json_append_key_int(json, "ttl", r->ttl, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "data", r->data, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "]");
    return rc;
}

static int np_run_dns(np_core_t *core, const char *target, const char *options_json,
                      lt_probe_result_t *result)
{
    char type_text[32];
    char server[128];
    bool tcp = np_bool_option(options_json, "tcp", false);
    uint32_t timeout_ms = np_u32_option(options_json, "timeout_ms", core->config.timeout_ms, 1u, 600000u);
    uint16_t type;
    lt_dns_message_t message;
    lt_buf_t *json = NULL;
    int rc;

    np_string_option(options_json, "type", "A", type_text, sizeof(type_text));
    np_string_option(options_json, "server", core->config.dns_server, server, sizeof(server));
    type = lt_dns_type_from_name(type_text);
    if (type == 0u) {
        return -EINVAL;
    }
    rc = lt_dns_query(server[0] == '\0' ? NULL : server, target, type, timeout_ms, tcp, &message);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_new(8192u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "query", target, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "type", lt_dns_type_name(type), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "server", server, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "tcp", tcp, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "rcode", message.rcode, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",");
    rc = rc != 0 ? rc : np_append_dns_records(json, &message);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = np_set_result_json(result, json);
    }
    lt_buf_free(json);
    return rc;
}

static int np_run_http(np_core_t *core, const char *target, const char *options_json,
                       lt_probe_result_t *result)
{
    char method[16];
    uint32_t timeout_ms = np_u32_option(options_json, "timeout_ms", core->config.timeout_ms, 1u, 600000u);
    uint32_t body_limit = np_u32_option(options_json, "body_limit", 4096u, 0u, 1024u * 1024u);
    lt_http_client_result_t h;
    lt_buf_t *json = NULL;
    int rc;

    np_string_option(options_json, "method", "GET", method, sizeof(method));
    rc = lt_http_client_request(method, target, timeout_ms, body_limit, &h);
    if (rc == -ENOTSUP) {
        return np_unavailable(result, "https", "HTTPS timing requires NETPROBE_ENABLE_OPENSSL=ON");
    }
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_new(2048u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_appendf(json,
        "{\"available\":%s,\"status\":%d,\"dns_ms\":%lld,\"connect_ms\":%lld,"
        "\"first_byte_ms\":%lld,\"total_ms\":%lld,\"bytes_read\":%llu,",
        h.available ? "true" : "false", h.status,
        (long long)h.dns_ms, (long long)h.connect_ms, (long long)h.first_byte_ms,
        (long long)h.total_ms, (unsigned long long)h.bytes_read);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "final_url", h.final_url, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "summary", h.summary, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = np_set_result_json(result, json);
    }
    lt_buf_free(json);
    return rc;
}

static int np_run_tls(np_core_t *core, const char *target, const char *options_json,
                      lt_probe_result_t *result)
{
    lt_addr_hostport_t hp;
    char sni[256];
    char alpn[128];
    lt_tls_result_t t;
    uint32_t timeout_ms = np_u32_option(options_json, "timeout_ms", core->config.timeout_ms, 1u, 600000u);
    int rc = lt_addr_parse_hostport(target, 443u, &hp);

    if (rc != 0) {
        return rc;
    }
    np_string_option(options_json, "sni", hp.host, sni, sizeof(sni));
    np_string_option(options_json, "alpn", "h2,http/1.1", alpn, sizeof(alpn));
    rc = lt_tls_probe(hp.host, hp.port, sni, alpn, timeout_ms, &t);
    if (rc == -ENOTSUP) {
        return np_unavailable(result, "tls", "OpenSSL support is optional and is not enabled in this build");
    }
    if (rc != 0) {
        return rc;
    }
    {
        lt_buf_t *json = NULL;
        rc = lt_buf_new(4096u, &json);
        if (rc != 0) {
            return rc;
        }
        rc = lt_buf_appendf(json, "{\"available\":%s,\"verified\":%s,\"handshake_ms\":%lld,",
                            t.available ? "true" : "false", t.verified ? "true" : "false",
                            (long long)t.handshake_ms);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "protocol", t.protocol, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "cipher", t.cipher, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "subject", t.subject, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "issuer", t.issuer, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "not_before", t.not_before, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "not_after", t.not_after, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "alpn", t.alpn, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
        if (rc == 0) {
            rc = np_set_result_json(result, json);
        }
        lt_buf_free(json);
        return rc;
    }
}

static int np_run_trace(np_core_t *core, const char *target, const char *options_json,
                        lt_probe_result_t *result)
{
    char method_text[32];
    lt_trace_result_t tr;
    lt_trace_method_t method;
    uint16_t port = np_u16_option(options_json, "port", 33434u);
    uint8_t max_hops = (uint8_t)np_u32_option(options_json, "max_hops", 30u, 1u, LT_TRACE_MAX_HOPS);
    uint32_t timeout_ms = np_u32_option(options_json, "timeout_ms", core->config.timeout_ms, 1u, 600000u);
    int rc;

    np_string_option(options_json, "method", "udp", method_text, sizeof(method_text));
    method = lt_trace_method_from_name(method_text);
    rc = lt_trace_probe(target, method, port, max_hops, timeout_ms, &tr);
    if (rc == -ENOTSUP) {
        return np_unavailable(result, "trace", "traceroute raw probe helper is not available in this build");
    }
    return rc;
}

static int np_run_scan(np_core_t *core, const char *target, const char *options_json,
                       lt_probe_result_t *result)
{
    char ports_text[4096];
    lt_addr_port_list_t ports;
    lt_addr_cidr_t cidr;
    bool is_cidr;
    lt_buf_t *json = NULL;
    uint32_t timeout_ms = np_u32_option(options_json, "connect_timeout_ms", core->config.timeout_ms, 1u, 600000u);
    size_t host_count = 0u;
    size_t result_count = 0u;
    bool truncated = false;
    int rc;

    np_string_option(options_json, "ports", "80,443", ports_text, sizeof(ports_text));
    rc = lt_addr_parse_ports(ports_text, &ports);
    if (rc != 0) {
        return rc;
    }
    is_cidr = strchr(target, '/') != NULL && lt_addr_parse_cidr(target, &cidr) == 0;
    rc = lt_buf_new(32768u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{\"hosts\":[");
    for (;;) {
        char host[128];
        size_t pi;

        if (is_cidr) {
            rc = lt_addr_cidr_next(&cidr, host, sizeof(host));
            if (rc == -ENOENT) {
                rc = 0;
                break;
            }
            if (rc != 0) {
                break;
            }
        } else {
            if (host_count > 0u) {
                break;
            }
            np_copy(host, sizeof(host), target);
        }
        host_count++;
        if (host_count > NP_MAX_SCAN_HOSTS) {
            truncated = true;
            break;
        }
        if (host_count != 1u) {
            rc = lt_buf_append_cstr(json, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "host", host, false);
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"ports\":[");
        for (pi = 0u; rc == 0 && pi < ports.count; pi++) {
            lt_connect_result_t c;
            int probe_rc = lt_connect_timed(host, ports.ports[pi], timeout_ms, &c);
            if (pi != 0u) {
                rc = lt_buf_append_cstr(json, ",");
            }
            rc = rc != 0 ? rc : lt_buf_appendf(json,
                "{\"port\":%u,\"state\":\"%s\",\"connect_ms\":%lld,\"error_code\":%d}",
                (unsigned)ports.ports[pi], c.connected ? "open" : "closed",
                (long long)c.connect_ms, probe_rc == 0 ? 0 : -probe_rc);
            result_count++;
            if (result_count >= NP_MAX_SCAN_HOSTS * 4u || lt_buf_size(json) > LT_PROBE_RESULT_JSON_LEN - 2048u) {
                truncated = true;
                break;
            }
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, "]}");
        if (truncated) {
            break;
        }
    }
    rc = rc != 0 ? rc : lt_buf_appendf(json,
        "],\"host_count\":%zu,\"port_count\":%zu,\"truncated\":%s}",
        host_count, ports.count, truncated ? "true" : "false");
    if (rc == 0) {
        rc = np_set_result_json(result, json);
    }
    lt_buf_free(json);
    return rc;
}

static int np_run_rdns(np_core_t *core, const char *target, const char *options_json,
                       lt_probe_result_t *result)
{
    char ptr[256];
    char server[128];
    uint32_t timeout_ms = np_u32_option(options_json, "timeout_ms", core->config.timeout_ms, 1u, 600000u);
    int rc = lt_addr_reverse_name(target, ptr, sizeof(ptr));

    if (rc != 0) {
        return rc;
    }
    np_string_option(options_json, "server", core->config.dns_server, server, sizeof(server));
    {
        lt_dns_message_t message;
        lt_buf_t *json = NULL;

        rc = lt_dns_query(server[0] == '\0' ? NULL : server, ptr, LT_DNS_PTR, timeout_ms, false, &message);
        if (rc != 0) {
            return rc;
        }
        rc = lt_buf_new(8192u, &json);
        if (rc != 0) {
            return rc;
        }
        rc = lt_buf_append_cstr(json, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "ip", target, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(json, "ptr_name", ptr, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",");
        rc = rc != 0 ? rc : np_append_dns_records(json, &message);
        rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
        if (rc == 0) {
            rc = np_set_result_json(result, json);
        }
        lt_buf_free(json);
        return rc;
    }
}

static int np_run_whois(np_core_t *core, const char *target, const char *options_json,
                        lt_probe_result_t *result)
{
    char server[128];
    char service[16] = "43";
    char query[512];
    uint32_t timeout_ms = np_u32_option(options_json, "timeout_ms", core->config.timeout_ms, 1u, 600000u);
    uint32_t limit = np_u32_option(options_json, "body_limit", 8192u, 128u, 32768u);
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *it;
    lt_buf_t *response = NULL;
    lt_buf_t *json = NULL;
    int fd = -1;
    int rc;

    if (target == NULL || target[0] == '\0') {
        return -EINVAL;
    }
    np_string_option(options_json, "server", "whois.iana.org", server, sizeof(server));
    if (snprintf(query, sizeof(query), "%s\r\n", target) >= (int)sizeof(query)) {
        return -ENOSPC;
    }
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    if (getaddrinfo(server, service, &hints, &res) != 0) {
        return -EADDRNOTAVAIL;
    }
    for (it = res; it != NULL; it = it->ai_next) {
        struct pollfd pfd;
        int err = 0;
        socklen_t err_len = sizeof(err);

        fd = lt_socket_nonblock(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (connect(fd, it->ai_addr, it->ai_addrlen) != 0 && errno != EINPROGRESS) {
            close(fd);
            fd = -1;
            continue;
        }
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        rc = poll(&pfd, 1u, (int)timeout_ms);
        if (rc <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0 || err != 0) {
            close(fd);
            fd = -1;
            continue;
        }
        break;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        return -ETIMEDOUT;
    }
    rc = lt_buf_new(limit + 1u, &response);
    if (rc != 0) {
        close(fd);
        return rc;
    }
    {
        size_t sent = 0u;
        size_t query_len = strlen(query);
        while (sent < query_len) {
            ssize_t n = send(fd, query + sent, query_len - sent, 0);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    struct pollfd pfd;
                    pfd.fd = fd;
                    pfd.events = POLLOUT;
                    pfd.revents = 0;
                    if (poll(&pfd, 1u, (int)timeout_ms) <= 0) {
                        lt_buf_free(response);
                        close(fd);
                        return -ETIMEDOUT;
                    }
                    continue;
                }
                rc = -errno;
                lt_buf_free(response);
                close(fd);
                return rc;
            }
            sent += (size_t)n;
        }
    }
    for (;;) {
        char chunk[1024];
        struct pollfd pfd;
        ssize_t n;

        if (lt_buf_size(response) >= limit) {
            break;
        }
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        rc = poll(&pfd, 1u, (int)timeout_ms);
        if (rc == 0) {
            break;
        }
        if (rc < 0) {
            rc = -errno;
            lt_buf_free(response);
            close(fd);
            return rc;
        }
        n = recv(fd, chunk, sizeof(chunk), 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            rc = -errno;
            lt_buf_free(response);
            close(fd);
            return rc;
        }
        if (n == 0) {
            break;
        }
        if (lt_buf_size(response) + (size_t)n > limit) {
            n = (ssize_t)(limit - lt_buf_size(response));
        }
        rc = lt_buf_append(response, chunk, (size_t)n);
        if (rc != 0) {
            lt_buf_free(response);
            close(fd);
            return rc;
        }
    }
    close(fd);
    rc = lt_buf_new(limit + 512u, &json);
    if (rc != 0) {
        lt_buf_free(response);
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "server", server, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "bytes", (int64_t)lt_buf_size(response), true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "truncated", lt_buf_size(response) >= limit, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "text", lt_buf_data(response), true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = np_set_result_json(result, json);
    }
    lt_buf_free(response);
    lt_buf_free(json);
    return rc;
}

static int np_run_udp(np_core_t *core, const char *target, const char *options_json,
                      lt_probe_result_t *result)
{
    lt_addr_hostport_t hp;
    char payload_hex[1024];
    unsigned char payload[512];
    size_t payload_len = 0u;
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    char service[16];
    uint32_t timeout_ms = np_u32_option(options_json, "timeout_ms", core->config.timeout_ms, 1u, 600000u);
    lt_buf_t *json = NULL;
    int fd;
    int rc;

    rc = lt_addr_parse_hostport(target, np_u16_option(options_json, "port", 7u), &hp);
    if (rc != 0) {
        return rc;
    }
    np_string_option(options_json, "payload_hex", "", payload_hex, sizeof(payload_hex));
    if (payload_hex[0] != '\0') {
        rc = lt_hex_decode(payload_hex, payload, sizeof(payload), &payload_len);
        if (rc != 0) {
            return rc;
        }
    }
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    (void)snprintf(service, sizeof(service), "%u", (unsigned)hp.port);
    if (getaddrinfo(hp.host, service, &hints, &res) != 0 || res == NULL) {
        return -EADDRNOTAVAIL;
    }
    fd = lt_socket_cloexec(res->ai_family, SOCK_DGRAM, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        return -errno;
    }
    if (sendto(fd, payload, payload_len, 0, res->ai_addr, res->ai_addrlen) < 0) {
        rc = -errno;
        close(fd);
        freeaddrinfo(res);
        return rc;
    }
    {
        struct pollfd pfd;
        char reply[512];
        ssize_t n = 0;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        rc = poll(&pfd, 1u, (int)timeout_ms);
        if (rc > 0) {
            n = recv(fd, reply, sizeof(reply), 0);
        }
        close(fd);
        freeaddrinfo(res);
        rc = lt_buf_new(512u, &json);
        if (rc != 0) {
            return rc;
        }
        rc = lt_buf_appendf(json,
            "{\"sent_bytes\":%zu,\"response\":%s,\"response_bytes\":%lld,\"timeout_ms\":%u}",
            payload_len, n > 0 ? "true" : "false", (long long)(n > 0 ? n : 0), timeout_ms);
        if (rc == 0) {
            rc = np_set_result_json(result, json);
        }
        lt_buf_free(json);
        return rc;
    }
}

static int np_run_pmtu(lt_probe_result_t *result)
{
    return np_unavailable(result, "pmtu",
                          "Path MTU probing requires raw/socket DF probe support and is not enabled in this build");
}

static int np_run_perf(lt_probe_result_t *result)
{
    return np_unavailable(result, "perf",
                          "Use netprobe perf server/client CLI for cooperative bandwidth tests");
}

int np_core_run_probe(np_core_t *core, const char *type, const char *target,
                      const char *options_json, lt_probe_result_t *out_result)
{
    lt_probe_result_t local;
    lt_probe_result_t *result;
    int rc;

    if (core == NULL || type == NULL || target == NULL) {
        return -EINVAL;
    }
    result = out_result == NULL ? &local : out_result;
    rc = lt_probe_result_init(result, type, target);
    if (rc != 0) {
        return rc;
    }
    if (strcasecmp(type, "ping") == 0) {
        rc = np_run_ping(core, target, options_json, result);
    } else if (strcasecmp(type, "tcp") == 0) {
        rc = np_run_tcp(core, target, options_json, result);
    } else if (strcasecmp(type, "dns") == 0) {
        rc = np_run_dns(core, target, options_json, result);
    } else if (strcasecmp(type, "http") == 0 || strcasecmp(type, "https") == 0) {
        rc = np_run_http(core, target, options_json, result);
    } else if (strcasecmp(type, "tls") == 0) {
        rc = np_run_tls(core, target, options_json, result);
    } else if (strcasecmp(type, "trace") == 0 || strcasecmp(type, "mtr") == 0) {
        rc = np_run_trace(core, target, options_json, result);
    } else if (strcasecmp(type, "scan") == 0 || strcasecmp(type, "discover") == 0) {
        rc = np_run_scan(core, target, options_json, result);
    } else if (strcasecmp(type, "rdns") == 0) {
        rc = np_run_rdns(core, target, options_json, result);
    } else if (strcasecmp(type, "whois") == 0) {
        rc = np_run_whois(core, target, options_json, result);
    } else if (strcasecmp(type, "udp") == 0) {
        rc = np_run_udp(core, target, options_json, result);
    } else if (strcasecmp(type, "pmtu") == 0) {
        rc = np_run_pmtu(result);
    } else if (strcasecmp(type, "perf") == 0) {
        rc = np_run_perf(result);
    } else {
        rc = -EINVAL;
    }
    if (rc == 0 && strcmp(result->capability_status, "unavailable") == 0) {
        (void)lt_probe_result_finish(result, "unavailable", ENOTSUP, "capability unavailable");
    } else if (rc == 0) {
        (void)lt_probe_result_finish(result, "done", 0, "");
    } else if (strcmp(result->capability_status, "unavailable") == 0) {
        (void)lt_probe_result_finish(result, "unavailable", -rc, "capability unavailable");
        rc = 0;
    } else {
        (void)lt_probe_result_finish(result, "error", -rc, strerror(-rc));
    }
    (void)lt_probe_history_add(&core->history, result);
    return rc;
}

int np_core_health_json(const np_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", "netprobe", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "version", NP_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "history_count", (int64_t)core->history.count, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "started_ms", (int64_t)core->started_ms, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out,
        ",\"capabilities\":[\"ping\",\"tcp\",\"udp\",\"dns\",\"http\",\"tls\","
        "\"trace\",\"mtr\",\"scan\",\"discover\",\"rdns\",\"whois\",\"pmtu\",\"perf\"]}");
    return rc;
}

int np_core_capabilities_json(lt_buf_t *out)
{
    if (out == NULL) {
        return -EINVAL;
    }
    return lt_buf_append_cstr(out,
        "{\"capabilities\":["
        "{\"name\":\"ping\",\"methods\":[\"icmp\",\"tcp\"],\"raw_required\":\"icmp\"},"
        "{\"name\":\"trace\",\"methods\":[\"udp\",\"icmp\",\"tcp\"],\"available\":false},"
        "{\"name\":\"dns\",\"types\":[\"A\",\"AAAA\",\"CNAME\",\"MX\",\"TXT\",\"NS\",\"PTR\",\"SRV\"]},"
        "{\"name\":\"tcp\",\"banner\":true},"
        "{\"name\":\"udp\",\"payload\":\"hex\"},"
#ifdef NETPROBE_ENABLE_OPENSSL
        "{\"name\":\"http\",\"https\":true},"
        "{\"name\":\"tls\",\"available\":true,\"provider\":\"OpenSSL\"},"
#else
        "{\"name\":\"http\",\"https\":false,\"reason\":\"requires NETPROBE_ENABLE_OPENSSL=ON\"},"
        "{\"name\":\"tls\",\"available\":false,\"reason\":\"optional OpenSSL not enabled\"},"
#endif
        "{\"name\":\"scan\",\"mode\":\"connect\"},"
        "{\"name\":\"rdns\"},"
        "{\"name\":\"whois\",\"mode\":\"tcp/43\",\"default_server\":\"whois.iana.org\"},"
        "{\"name\":\"pmtu\",\"available\":false},"
        "{\"name\":\"perf\",\"mode\":\"cooperative-cli\"}"
        "]}");
}

int np_core_presets_json(lt_buf_t *out)
{
    if (out == NULL) {
        return -EINVAL;
    }
    return lt_buf_append_cstr(out,
        "{\"presets\":["
        "{\"name\":\"Quick Ping\",\"type\":\"ping\",\"options\":{\"method\":\"tcp\",\"count\":3,\"port\":80}},"
        "{\"name\":\"DNS A/AAAA\",\"type\":\"dns\",\"options\":{\"type\":\"A\"}},"
        "{\"name\":\"HTTP Timing\",\"type\":\"http\",\"options\":{\"method\":\"GET\",\"body_limit\":4096}},"
        "{\"name\":\"WHOIS\",\"type\":\"whois\",\"options\":{\"server\":\"whois.iana.org\",\"body_limit\":8192}},"
        "{\"name\":\"Common Ports\",\"type\":\"scan\",\"options\":{\"ports\":\"22,80,443,8080,8443\",\"connect_timeout_ms\":800}}"
        "]}");
}

int np_core_history_json(const np_core_t *core, lt_buf_t *out)
{
    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    return lt_probe_history_json(&core->history, out);
}

const lt_probe_result_t *np_core_find_result(const np_core_t *core, const char *id)
{
    if (core == NULL) {
        return NULL;
    }
    return lt_probe_history_find(&core->history, id);
}
