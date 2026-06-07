#include "na_core.h"

#include <tools/addr.h>
#include <tools/json.h>
#include <tools/time.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static uint32_t na_bound_u32(uint32_t value, uint32_t fallback, uint32_t min, uint32_t max)
{
    if (value == 0u) {
        value = fallback;
    }
    if (value < min) {
        value = min;
    }
    if (value > max) {
        value = max;
    }
    return value;
}

void na_config_defaults(na_config_t *config)
{
    if (config != NULL) {
        memset(config, 0, sizeof(*config));
        config->flow_idle_ms = 60000u;
        config->top_n = 20u;
        config->max_events = NA_MAX_EVENTS;
        config->max_findings = NA_MAX_FINDINGS;
        config->warn_conntrack_pct = 80.0;
    }
}

int na_core_init(na_core_t *core, const na_config_t *config)
{
    na_config_t defaults;

    if (core == NULL) {
        return -EINVAL;
    }
    memset(core, 0, sizeof(*core));
    if (config == NULL) {
        na_config_defaults(&defaults);
        config = &defaults;
    }
    core->config = *config;
    core->config.flow_idle_ms = na_bound_u32(core->config.flow_idle_ms, 60000u, 1000u, 3600000u);
    core->config.top_n = na_bound_u32(core->config.top_n, 20u, 1u, 64u);
    core->config.max_events = na_bound_u32(core->config.max_events, NA_MAX_EVENTS, 1u, NA_MAX_EVENTS);
    core->config.max_findings = na_bound_u32(core->config.max_findings, NA_MAX_FINDINGS, 1u, NA_MAX_FINDINGS);
    lt_flow_table_init(&core->flows);
    core->started_ms = lt_time_wall_ms();
    return 0;
}

void na_core_free(na_core_t *core)
{
    (void)core;
}

const char *na_severity_name(na_severity_t severity)
{
    switch (severity) {
    case NA_SEV_LOW:
        return "low";
    case NA_SEV_MEDIUM:
        return "medium";
    case NA_SEV_HIGH:
        return "high";
    case NA_SEV_CRITICAL:
        return "critical";
    case NA_SEV_INFO:
    default:
        return "info";
    }
}

int na_severity_from_name(const char *name, na_severity_t *out)
{
    if (out == NULL) {
        return -EINVAL;
    }
    if (name == NULL || name[0] == '\0' || strcasecmp(name, "all") == 0) {
        *out = NA_SEV_INFO;
    } else if (strcasecmp(name, "info") == 0) {
        *out = NA_SEV_INFO;
    } else if (strcasecmp(name, "low") == 0) {
        *out = NA_SEV_LOW;
    } else if (strcasecmp(name, "medium") == 0) {
        *out = NA_SEV_MEDIUM;
    } else if (strcasecmp(name, "high") == 0) {
        *out = NA_SEV_HIGH;
    } else if (strcasecmp(name, "critical") == 0) {
        *out = NA_SEV_CRITICAL;
    } else {
        return -EINVAL;
    }
    return 0;
}

static void na_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst != NULL && dst_size > 0u) {
        (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
    }
}

static na_finding_t *na_find_finding(na_core_t *core, const char *rule, const char *flow_key,
                                     const char *title)
{
    size_t i;

    for (i = 0u; i < NA_MAX_FINDINGS; i++) {
        na_finding_t *finding = &core->findings[i];
        if (finding->used && strcmp(finding->rule, rule) == 0 &&
            strcmp(finding->flow_key, flow_key) == 0 && strcmp(finding->title, title) == 0) {
            return finding;
        }
    }
    return NULL;
}

static na_finding_t *na_alloc_finding(na_core_t *core)
{
    size_t i;
    size_t oldest = 0u;
    bool have_oldest = false;

    for (i = 0u; i < core->config.max_findings; i++) {
        if (!core->findings[i].used) {
            core->findings[i].used = true;
            core->finding_count++;
            return &core->findings[i];
        }
        if (!have_oldest || core->findings[i].last_seen_ms < core->findings[oldest].last_seen_ms) {
            oldest = i;
            have_oldest = true;
        }
    }
    memset(&core->findings[oldest], 0, sizeof(core->findings[oldest]));
    core->findings[oldest].used = true;
    return &core->findings[oldest];
}

static void na_update_finding(na_core_t *core, const na_event_t *event)
{
    na_finding_t *finding = na_find_finding(core, event->rule, event->flow_key, event->title);

    if (finding == NULL) {
        finding = na_alloc_finding(core);
        (void)snprintf(finding->id, sizeof(finding->id), "finding-%llu",
                       (unsigned long long)core->event_sequence);
        finding->severity = event->severity;
        finding->hook = event->hook;
        na_copy(finding->rule, sizeof(finding->rule), event->rule);
        na_copy(finding->title, sizeof(finding->title), event->title);
        na_copy(finding->flow_key, sizeof(finding->flow_key), event->flow_key);
        na_copy(finding->recommendation, sizeof(finding->recommendation), event->recommendation);
        na_copy(finding->confidence, sizeof(finding->confidence), "medium");
        finding->first_seen_ms = event->time_ms;
    }
    finding->count++;
    finding->last_seen_ms = event->time_ms;
    na_copy(finding->evidence, sizeof(finding->evidence), event->evidence);
    if (event->severity > finding->severity) {
        finding->severity = event->severity;
    }
}

static void na_add_event(na_core_t *core, na_severity_t severity, const char *rule,
                         const char *title, const lt_packet_info_t *packet,
                         const lt_flow_t *flow, const lt_proto_info_t *proto,
                         const char *evidence, const char *recommendation)
{
    na_event_t *event;

    if (core == NULL || rule == NULL || title == NULL || packet == NULL) {
        return;
    }
    event = &core->events[core->event_next];
    memset(event, 0, sizeof(*event));
    event->id = ++core->event_sequence;
    event->time_ms = packet->time_ms == 0 ? lt_time_wall_ms() : packet->time_ms;
    event->severity = severity;
    event->hook = packet->hook;
    event->stage = packet->stage;
    na_copy(event->rule, sizeof(event->rule), rule);
    na_copy(event->title, sizeof(event->title), title);
    if (flow != NULL) {
        na_copy(event->flow_key, sizeof(event->flow_key), flow->key_text);
    }
    na_copy(event->evidence, sizeof(event->evidence), evidence);
    na_copy(event->recommendation, sizeof(event->recommendation), recommendation);
    if (proto != NULL && proto->kind != LT_PROTO_KIND_UNKNOWN) {
        (void)snprintf(event->proto, sizeof(event->proto), "%s:%s",
                       lt_proto_kind_name(proto->kind), proto->summary);
    }
    core->event_next = (core->event_next + 1u) % core->config.max_events;
    if (core->event_count < core->config.max_events) {
        core->event_count++;
    }
    na_update_finding(core, event);
}

static bool na_tcp_syn(const lt_packet_info_t *packet)
{
    return packet->l4 == LT_PACKET_L4_TCP && (packet->tcp_flags & 0x02u) != 0u &&
           (packet->tcp_flags & 0x10u) == 0u;
}

static bool na_risky_port(uint16_t port, na_severity_t *severity, const char **name)
{
    switch (port) {
    case 21u:
        *severity = NA_SEV_HIGH;
        *name = "FTP cleartext service exposed";
        return true;
    case 23u:
        *severity = NA_SEV_HIGH;
        *name = "Telnet service exposed";
        return true;
    case 80u:
    case 8080u:
        *severity = NA_SEV_MEDIUM;
        *name = "Plain HTTP service exposed";
        return true;
    case 139u:
    case 445u:
        *severity = NA_SEV_MEDIUM;
        *name = "SMB/NetBIOS service exposed";
        return true;
    case 3389u:
    case 5900u:
        *severity = NA_SEV_HIGH;
        *name = "Remote desktop service exposed";
        return true;
    default:
        return false;
    }
}

static na_scan_source_t *na_scan_source_for(na_core_t *core, const char *src, int64_t now_ms)
{
    size_t i;
    size_t oldest = 0u;

    for (i = 0u; i < NA_MAX_SCAN_SOURCES; i++) {
        if (core->scans[i].src[0] != '\0' && strcmp(core->scans[i].src, src) == 0) {
            return &core->scans[i];
        }
        if (core->scans[i].src[0] == '\0') {
            na_copy(core->scans[i].src, sizeof(core->scans[i].src), src);
            core->scans[i].first_ms = now_ms;
            core->scans[i].last_ms = now_ms;
            return &core->scans[i];
        }
        if (core->scans[i].last_ms < core->scans[oldest].last_ms) {
            oldest = i;
        }
    }
    memset(&core->scans[oldest], 0, sizeof(core->scans[oldest]));
    na_copy(core->scans[oldest].src, sizeof(core->scans[oldest].src), src);
    core->scans[oldest].first_ms = now_ms;
    core->scans[oldest].last_ms = now_ms;
    return &core->scans[oldest];
}

static void na_rule_port_scan(na_core_t *core, const lt_packet_info_t *packet,
                              const lt_flow_t *flow)
{
    na_scan_source_t *source;
    size_t i;

    if (!na_tcp_syn(packet) || packet->src[0] == '\0') {
        return;
    }
    source = na_scan_source_for(core, packet->src, packet->time_ms);
    if (packet->time_ms - source->first_ms > 60000) {
        source->port_count = 0u;
        source->first_ms = packet->time_ms;
        source->alerted = false;
    }
    source->last_ms = packet->time_ms;
    for (i = 0u; i < source->port_count; i++) {
        if (source->ports[i] == packet->dst_port) {
            return;
        }
    }
    if (source->port_count < NA_MAX_SCAN_PORTS) {
        source->ports[source->port_count++] = packet->dst_port;
    }
    if (!source->alerted && source->port_count >= 8u) {
        char evidence[NA_LONG_TEXT_LEN];
        source->alerted = true;
        (void)snprintf(evidence, sizeof(evidence), "source %s touched %zu distinct destination ports within 60s",
                       packet->src, source->port_count);
        na_add_event(core, NA_SEV_HIGH, "port_scan", "Possible port scan", packet, flow, NULL,
                     evidence, "Confirm the source and add firewall rate limits or deny rules if unauthorized.");
    }
}

static void na_apply_rules(na_core_t *core, const lt_packet_info_t *packet,
                           const lt_flow_t *flow, const lt_proto_info_t *proto)
{
    na_severity_t severity;
    const char *title;

    if (na_risky_port(packet->dst_port, &severity, &title) &&
        (packet->hook == LT_PACKET_HOOK_INPUT || packet->hook == LT_PACKET_HOOK_FORWARD ||
         packet->hook == LT_PACKET_HOOK_PACKET) && na_tcp_syn(packet)) {
        char evidence[NA_LONG_TEXT_LEN];
        (void)snprintf(evidence, sizeof(evidence), "%s -> %s:%u over %s on %s/%s",
                       packet->src, packet->dst, (unsigned)packet->dst_port,
                       lt_packet_l4_name(packet->l4), lt_packet_hook_name(packet->hook),
                       lt_packet_stage_name(packet->stage));
        na_add_event(core, severity, "risky_service", title, packet, flow, proto, evidence,
                     "Restrict exposure to trusted networks or replace cleartext services.");
    }
    if (proto != NULL && proto->kind == LT_PROTO_KIND_HTTP) {
        na_add_event(core, NA_SEV_MEDIUM, "http_plaintext", "Plain HTTP traffic observed",
                     packet, flow, proto, proto->summary,
                     "Prefer HTTPS or restrict this service to trusted management networks.");
    } else if (proto != NULL && proto->kind == LT_PROTO_KIND_TLS &&
               (strstr(proto->tls_version, "TLS1.0") != NULL ||
                strstr(proto->tls_version, "TLS1.1") != NULL)) {
        na_add_event(core, NA_SEV_MEDIUM, "tls_legacy", "Legacy TLS version observed",
                     packet, flow, proto, proto->summary,
                     "Disable TLS 1.0/1.1 and prefer TLS 1.2 or newer.");
    } else if (proto != NULL && proto->kind == LT_PROTO_KIND_DNS &&
               packet->hook == LT_PACKET_HOOK_FORWARD && packet->dst_port == 53u &&
               !lt_addr_is_private(packet->dst)) {
        na_add_event(core, NA_SEV_LOW, "dns_external", "Forwarded DNS to external resolver",
                     packet, flow, proto, proto->summary,
                     "Confirm resolver policy and consider forcing approved DNS resolvers.");
    }
    if (packet->hook == LT_PACKET_HOOK_INPUT && packet->src[0] != '\0' &&
        !lt_addr_is_private(packet->src) && na_tcp_syn(packet)) {
        char evidence[NA_LONG_TEXT_LEN];
        (void)snprintf(evidence, sizeof(evidence), "external source %s reached local destination %s:%u",
                       packet->src, packet->dst, (unsigned)packet->dst_port);
        na_add_event(core, NA_SEV_LOW, "external_input", "External INPUT connection attempt",
                     packet, flow, proto, evidence,
                     "Verify this local service is intentionally reachable.");
    }
    na_rule_port_scan(core, packet, flow);
}

int na_core_ingest_packet(na_core_t *core, const lt_packet_info_t *packet,
                          const void *data, size_t len)
{
    lt_flow_t *flow = NULL;
    lt_proto_info_t proto;
    int rc;

    if (core == NULL || packet == NULL) {
        return -EINVAL;
    }
    core->packets++;
    core->bytes += packet->packet_len;
    if ((size_t)packet->hook < sizeof(core->hook_counts) / sizeof(core->hook_counts[0])) {
        core->hook_counts[packet->hook]++;
    }
    rc = lt_flow_table_add_packet(&core->flows, packet, &flow);
    if (rc != 0) {
        return rc;
    }
    lt_proto_info_init(&proto);
    if (data != NULL && len > 0u && lt_proto_parse(packet, data, len, &proto) == 0 &&
        (size_t)proto.kind < sizeof(core->proto_counts) / sizeof(core->proto_counts[0])) {
        core->proto_counts[proto.kind]++;
    }
    na_apply_rules(core, packet, flow, &proto);
    return 0;
}

int na_core_sample_system(na_core_t *core)
{
    lt_net_snapshot_t snapshot;
    int rc;

    if (core == NULL) {
        return -EINVAL;
    }
    rc = lt_net_collect(&snapshot);
    if (rc != 0) {
        return rc;
    }
    core->last_net = snapshot;
    core->has_net = true;
    if (snapshot.conntrack.available && snapshot.conntrack.max > 0u) {
        double pct = ((double)snapshot.conntrack.count * 100.0) / (double)snapshot.conntrack.max;
        if (pct >= core->config.warn_conntrack_pct) {
            lt_packet_info_t pseudo;
            lt_flow_t flow;
            char evidence[NA_LONG_TEXT_LEN];

            memset(&pseudo, 0, sizeof(pseudo));
            memset(&flow, 0, sizeof(flow));
            pseudo.hook = LT_PACKET_HOOK_UNKNOWN;
            pseudo.stage = LT_PACKET_STAGE_UNKNOWN;
            pseudo.time_ms = snapshot.time_ms;
            na_copy(flow.key_text, sizeof(flow.key_text), "system/conntrack");
            (void)snprintf(evidence, sizeof(evidence), "conntrack %llu/%llu %.1f%%",
                           (unsigned long long)snapshot.conntrack.count,
                           (unsigned long long)snapshot.conntrack.max, pct);
            na_add_event(core, NA_SEV_HIGH, "conntrack_pressure", "Conntrack table pressure",
                         &pseudo, &flow, NULL, evidence,
                         "Increase conntrack capacity or investigate connection churn.");
        }
    }
    return 0;
}

size_t na_core_expire(na_core_t *core, int64_t now_ms)
{
    if (core == NULL) {
        return 0u;
    }
    return lt_flow_table_expire(&core->flows, now_ms, (int64_t)core->config.flow_idle_ms);
}

static int na_append_event_json(lt_buf_t *out, const na_event_t *event)
{
    int rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "id", (int64_t)event->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "time_ms", event->time_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "severity", na_severity_name(event->severity), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "hook", lt_packet_hook_name(event->hook), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "stage", lt_packet_stage_name(event->stage), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "rule", event->rule, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "title", event->title, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "flow_key", event->flow_key, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "evidence", event->evidence, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "recommendation", event->recommendation, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "proto", event->proto, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int na_append_finding_json(lt_buf_t *out, const na_finding_t *finding)
{
    int rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", finding->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "severity", na_severity_name(finding->severity), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "title", finding->title, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "hook", lt_packet_hook_name(finding->hook), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "rule", finding->rule, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "flow_key", finding->flow_key, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "first_seen_ms", finding->first_seen_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "last_seen_ms", finding->last_seen_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "count", (int64_t)finding->count, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "evidence", finding->evidence, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "recommendation", finding->recommendation, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "confidence", finding->confidence, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int na_append_flow_json(lt_buf_t *out, const lt_flow_t *flow)
{
    int rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "key", flow->key_text, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "hook", lt_packet_hook_name(flow->key.hook), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "stage", lt_packet_stage_name(flow->key.stage), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "l4", lt_packet_l4_name(flow->key.l4), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "src", flow->key.src, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "dst", flow->key.dst, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "src_port", flow->key.src_port, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "dst_port", flow->key.dst_port, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "packets", (int64_t)flow->packets, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "bytes", (int64_t)flow->bytes, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "first_ms", flow->first_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "last_ms", flow->last_ms, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int na_core_health_json(const na_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", "netaudit", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "version", NA_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "started_ms", core->started_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "packets", (int64_t)core->packets, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "flows", (int64_t)core->flows.count, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "events", (int64_t)core->event_count, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "findings", (int64_t)core->finding_count, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"capabilities\":[\"af_packet\",\"nflog\",\"nft_hook\",\"flow\",\"dns\",\"http\",\"tls\",\"report\"]}");
    return rc;
}

int na_core_capabilities_json(lt_buf_t *out)
{
    if (out == NULL) {
        return -EINVAL;
    }
    return lt_buf_append_cstr(out,
        "{\"capabilities\":["
        "{\"name\":\"af_packet\",\"requires\":\"CAP_NET_RAW\"},"
        "{\"name\":\"nflog\",\"requires\":\"CAP_NET_ADMIN or root\",\"groups\":\"base..base+3\"},"
        "{\"name\":\"nft_hook\",\"table\":\"inet netaudit\",\"verdict\":\"unchanged\"},"
        "{\"name\":\"proto\",\"parsers\":[\"dns\",\"http\",\"tls-clienthello\"]},"
        "{\"name\":\"report\",\"formats\":[\"json\",\"html\"]}"
        "]}");
}

static int na_append_counts_json(const na_core_t *core, lt_buf_t *out)
{
    int rc = lt_buf_append_cstr(out, "\"counts\":{");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "packets", (int64_t)core->packets, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "bytes", (int64_t)core->bytes, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "flows", (int64_t)core->flows.count, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "events", (int64_t)core->event_count, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "findings", (int64_t)core->finding_count, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"hooks\":{");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "packet", (int64_t)core->hook_counts[LT_PACKET_HOOK_PACKET], false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "input", (int64_t)core->hook_counts[LT_PACKET_HOOK_INPUT], true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "forward", (int64_t)core->hook_counts[LT_PACKET_HOOK_FORWARD], true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "},\"protocols\":{");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "dns", (int64_t)core->proto_counts[LT_PROTO_KIND_DNS], false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "http", (int64_t)core->proto_counts[LT_PROTO_KIND_HTTP], true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "tls", (int64_t)core->proto_counts[LT_PROTO_KIND_TLS], true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}}");
    return rc;
}

static int na_append_top_json(const na_core_t *core, lt_buf_t *out)
{
    lt_flow_top_t top[64];
    size_t count;
    size_t i;
    int rc = lt_buf_append_cstr(out, "\"top_flows\":[");

    count = lt_flow_table_top(&core->flows, top, core->config.top_n);
    for (i = 0u; rc == 0 && i < count; i++) {
        rc = i == 0u ? rc : lt_buf_append_cstr(out, ",");
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "key", top[i].key, false);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "packets", (int64_t)top[i].packets, true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "bytes", (int64_t)top[i].bytes, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    return rc;
}

int na_core_snapshot_json(const na_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", "netaudit", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "version", NA_VERSION, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",");
    rc = rc != 0 ? rc : na_append_counts_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",");
    rc = rc != 0 ? rc : na_append_top_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"recent_events\":");
    rc = rc != 0 ? rc : na_core_events_json(core, "info", 12u, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"findings\":");
    rc = rc != 0 ? rc : na_core_findings_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static bool na_hook_filter_ok(const lt_flow_t *flow, const char *hook)
{
    if (hook == NULL || hook[0] == '\0' || strcmp(hook, "all") == 0) {
        return true;
    }
    return strcmp(lt_packet_hook_name(flow->key.hook), hook) == 0;
}

int na_core_flows_json(const na_core_t *core, const char *hook, size_t limit, lt_buf_t *out)
{
    size_t i;
    size_t emitted = 0u;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    if (limit == 0u || limit > LT_FLOW_MAX_FLOWS) {
        limit = core->config.top_n;
    }
    rc = lt_buf_append_cstr(out, "{\"flows\":[");
    for (i = 0u; rc == 0 && i < LT_FLOW_MAX_FLOWS && emitted < limit; i++) {
        const lt_flow_t *flow = &core->flows.flows[i];
        if (!flow->used || !na_hook_filter_ok(flow, hook)) {
            continue;
        }
        rc = emitted == 0u ? rc : lt_buf_append_cstr(out, ",");
        rc = rc != 0 ? rc : na_append_flow_json(out, flow);
        emitted++;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

static bool na_event_severity_ok(const na_event_t *event, const char *severity)
{
    na_severity_t min_sev;

    if (na_severity_from_name(severity, &min_sev) != 0) {
        min_sev = NA_SEV_INFO;
    }
    return event->severity >= min_sev;
}

int na_core_events_json(const na_core_t *core, const char *severity, size_t limit, lt_buf_t *out)
{
    size_t i;
    size_t emitted = 0u;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    if (limit == 0u || limit > core->config.max_events) {
        limit = core->config.max_events;
    }
    rc = lt_buf_append_cstr(out, "{\"events\":[");
    for (i = 0u; rc == 0 && i < core->event_count && emitted < limit; i++) {
        size_t pos = (core->event_next + core->config.max_events - 1u - i) % core->config.max_events;
        const na_event_t *event = &core->events[pos];
        if (!na_event_severity_ok(event, severity)) {
            continue;
        }
        rc = emitted == 0u ? rc : lt_buf_append_cstr(out, ",");
        rc = rc != 0 ? rc : na_append_event_json(out, event);
        emitted++;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int na_core_findings_json(const na_core_t *core, lt_buf_t *out)
{
    size_t i;
    size_t emitted = 0u;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"findings\":[");
    for (i = 0u; rc == 0 && i < core->config.max_findings; i++) {
        if (!core->findings[i].used) {
            continue;
        }
        rc = emitted == 0u ? rc : lt_buf_append_cstr(out, ",");
        rc = rc != 0 ? rc : na_append_finding_json(out, &core->findings[i]);
        emitted++;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int na_core_report_json(const na_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", "netaudit-report", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "version", NA_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "generated_ms", lt_time_wall_ms(), true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",");
    rc = rc != 0 ? rc : na_append_counts_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"findings\":");
    rc = rc != 0 ? rc : na_core_findings_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"events\":");
    rc = rc != 0 ? rc : na_core_events_json(core, "info", 64u, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int na_append_html_escaped(lt_buf_t *out, const char *text)
{
    const char *p = text == NULL ? "" : text;

    for (; *p != '\0'; p++) {
        if (*p == '<') {
            if (lt_buf_append_cstr(out, "&lt;") != 0) {
                return -ENOMEM;
            }
        } else if (*p == '>') {
            if (lt_buf_append_cstr(out, "&gt;") != 0) {
                return -ENOMEM;
            }
        } else if (*p == '&') {
            if (lt_buf_append_cstr(out, "&amp;") != 0) {
                return -ENOMEM;
            }
        } else if (*p == '"') {
            if (lt_buf_append_cstr(out, "&quot;") != 0) {
                return -ENOMEM;
            }
        } else if (lt_buf_append(out, p, 1u) != 0) {
            return -ENOMEM;
        }
    }
    return 0;
}

int na_core_report_html(const na_core_t *core, lt_buf_t *out)
{
    size_t i;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "<!doctype html><html><head><meta charset=\"utf-8\"><title>netaudit report</title>"
        "<style>body{font-family:system-ui,sans-serif;margin:24px;color:#172033}table{border-collapse:collapse;width:100%}"
        "td,th{border-bottom:1px solid #d8dee8;padding:8px;text-align:left}.high,.critical{color:#b42318}.medium{color:#b54708}</style>"
        "</head><body><h1>netaudit report</h1>");
    rc = rc != 0 ? rc : lt_buf_appendf(out, "<p>Packets: %llu, flows: %zu, findings: %zu</p>",
                                       (unsigned long long)core->packets, core->flows.count, core->finding_count);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "<h2>Findings</h2><table><thead><tr><th>Severity</th><th>Title</th><th>Evidence</th><th>Recommendation</th></tr></thead><tbody>");
    for (i = 0u; rc == 0 && i < core->config.max_findings; i++) {
        const na_finding_t *finding = &core->findings[i];
        if (!finding->used) {
            continue;
        }
        rc = lt_buf_appendf(out, "<tr><td class=\"%s\">%s</td><td>",
                            na_severity_name(finding->severity), na_severity_name(finding->severity));
        rc = rc != 0 ? rc : na_append_html_escaped(out, finding->title);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "</td><td>");
        rc = rc != 0 ? rc : na_append_html_escaped(out, finding->evidence);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "</td><td>");
        rc = rc != 0 ? rc : na_append_html_escaped(out, finding->recommendation);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "</td></tr>");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "</tbody></table></body></html>");
    return rc;
}
