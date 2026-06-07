#include "nd_core.h"

#include <tools/json.h>
#include <tools/time.h>

#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct nd_connection_summary {
    uint64_t tcp_total;
    uint64_t tcp_established;
    uint64_t tcp_listen;
    uint64_t tcp_time_wait;
    uint64_t tcp_close_wait;
    uint64_t udp_total;
    uint64_t unix_total;
} nd_connection_summary_t;

typedef struct nd_process_count {
    int pid;
    uint64_t sockets;
    char comm[128];
} nd_process_count_t;

static void nd_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    (void)snprintf(dst, dst_size, "%s", src);
}

void nd_config_defaults(nd_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->sample_ms = 1000u;
    config->history_seconds = 300u;
    nd_copy(config->exclude_ifaces, sizeof(config->exclude_ifaces), "lo");
    config->packet_snaplen = 128u;
    config->packet_max_per_tick = 512u;
    config->top_n = 20u;
    config->warn_utilization_pct = 80.0;
    config->warn_drop_rate = 10.0;
    config->warn_error_rate = 1.0;
    config->warn_retrans_rate = 10.0;
    config->warn_conntrack_pct = 80.0;
}

static bool nd_match_csv_glob(const char *patterns, const char *name)
{
    char copy[256];
    char *save = NULL;
    char *tok;

    if (patterns == NULL || patterns[0] == '\0' || name == NULL) {
        return false;
    }
    nd_copy(copy, sizeof(copy), patterns);
    tok = strtok_r(copy, ",", &save);
    while (tok != NULL) {
        while (*tok == ' ' || *tok == '\t') {
            tok++;
        }
        if (*tok != '\0' && fnmatch(tok, name, 0) == 0) {
            return true;
        }
        tok = strtok_r(NULL, ",", &save);
    }
    return false;
}

static bool nd_iface_allowed(const nd_core_t *core, const char *name)
{
    if (core->config.include_ifaces[0] != '\0' &&
        !nd_match_csv_glob(core->config.include_ifaces, name)) {
        return false;
    }
    if (nd_match_csv_glob(core->config.exclude_ifaces, name)) {
        return false;
    }
    return true;
}

static nd_iface_state_t *nd_find_state(nd_core_t *core, const char *name)
{
    size_t i;

    for (i = 0u; i < core->iface_count; i++) {
        if (strcmp(core->ifaces[i].name, name) == 0) {
            return &core->ifaces[i];
        }
    }
    return NULL;
}

static const nd_iface_state_t *nd_find_state_const(const nd_core_t *core, const char *name)
{
    size_t i;

    for (i = 0u; i < core->iface_count; i++) {
        if (strcmp(core->ifaces[i].name, name) == 0) {
            return &core->ifaces[i];
        }
    }
    return NULL;
}

static int nd_state_init_history(nd_iface_state_t *state, size_t capacity)
{
    int rc;

    rc = lt_sample_new(capacity, &state->rx_bps_history);
    rc = rc != 0 ? rc : lt_sample_new(capacity, &state->tx_bps_history);
    rc = rc != 0 ? rc : lt_sample_new(capacity, &state->rx_pps_history);
    rc = rc != 0 ? rc : lt_sample_new(capacity, &state->tx_pps_history);
    return rc;
}

static void nd_state_free(nd_iface_state_t *state)
{
    lt_sample_free(state->rx_bps_history);
    lt_sample_free(state->tx_bps_history);
    lt_sample_free(state->rx_pps_history);
    lt_sample_free(state->tx_pps_history);
}

int nd_core_init(nd_core_t *core, const nd_config_t *config)
{
    if (core == NULL) {
        return -EINVAL;
    }
    memset(core, 0, sizeof(*core));
    if (config != NULL) {
        core->config = *config;
    } else {
        nd_config_defaults(&core->config);
    }
    if (core->config.sample_ms == 0u) {
        core->config.sample_ms = 1000u;
    }
    if (core->config.history_seconds == 0u) {
        core->config.history_seconds = 300u;
    }
    if (core->config.top_n == 0u) {
        core->config.top_n = 20u;
    }
    if (core->config.packet_snaplen == 0u) {
        core->config.packet_snaplen = 128u;
    }
    if (core->config.packet_max_per_tick == 0u) {
        core->config.packet_max_per_tick = 512u;
    }
    lt_packet_sample_init(&core->packet_window);
    core->packet_window.available = 0;
    return 0;
}

void nd_core_free(nd_core_t *core)
{
    size_t i;

    if (core == NULL) {
        return;
    }
    for (i = 0u; i < core->iface_count; i++) {
        nd_state_free(&core->ifaces[i]);
    }
    lt_packet_sampler_free(core->packet_sampler);
    memset(core, 0, sizeof(*core));
}

static size_t nd_history_capacity(const nd_core_t *core)
{
    size_t capacity = (size_t)((core->config.history_seconds * 1000u) / core->config.sample_ms);

    if (capacity < 2u) {
        capacity = 2u;
    }
    if (capacity > 3600u) {
        capacity = 3600u;
    }
    return capacity;
}

static double nd_rate(uint64_t previous, uint64_t current, int64_t previous_ms, int64_t current_ms)
{
    double rate = 0.0;

    (void)lt_sample_rate(previous, current, previous_ms, current_ms, &rate);
    return rate;
}

static const char *nd_first_csv_value(const char *csv, char *out, size_t out_size)
{
    size_t i = 0u;

    if (out == NULL || out_size == 0u) {
        return NULL;
    }
    out[0] = '\0';
    if (csv == NULL) {
        return out;
    }
    while (*csv == ' ' || *csv == '\t' || *csv == ',') {
        csv++;
    }
    while (*csv != '\0' && *csv != ',' && i + 1u < out_size) {
        out[i++] = *csv++;
    }
    while (i > 0u && (out[i - 1u] == ' ' || out[i - 1u] == '\t')) {
        i--;
    }
    out[i] = '\0';
    return out;
}

static void nd_sample_packets(nd_core_t *core)
{
    char iface[ND_MAX_NAME];
    int rc;

    if (core == NULL) {
        return;
    }
    if (!core->config.packet_sample) {
        lt_packet_sampler_free(core->packet_sampler);
        core->packet_sampler = NULL;
        lt_packet_sample_init(&core->packet_window);
        core->packet_window.available = 0;
        core->packet_error = 0;
        return;
    }
    if (core->packet_sampler == NULL) {
        (void)nd_first_csv_value(core->config.packet_ifaces, iface, sizeof(iface));
        rc = lt_packet_sampler_open(iface[0] == '\0' ? NULL : iface,
                                    core->config.packet_snaplen,
                                    &core->packet_sampler);
        if (rc != 0) {
            lt_packet_sample_init(&core->packet_window);
            core->packet_window.available = 0;
            core->packet_error = -rc;
            return;
        }
    }
    lt_packet_sampler_reset(core->packet_sampler);
    rc = lt_packet_sampler_poll(core->packet_sampler, core->config.packet_max_per_tick);
    if (rc != 0) {
        core->packet_error = -rc;
    } else {
        core->packet_error = 0;
    }
    (void)lt_packet_sampler_snapshot(core->packet_sampler, &core->packet_window);
}

static int nd_update_iface_state(nd_core_t *core, const lt_net_iface_t *iface, int64_t now_ms)
{
    nd_iface_state_t *state = nd_find_state(core, iface->name);
    size_t capacity;
    int rc;

    if (state == NULL) {
        if (core->iface_count >= ND_MAX_IFACES) {
            return -ENOSPC;
        }
        state = &core->ifaces[core->iface_count++];
        memset(state, 0, sizeof(*state));
        nd_copy(state->name, sizeof(state->name), iface->name);
        capacity = nd_history_capacity(core);
        rc = nd_state_init_history(state, capacity);
        if (rc != 0) {
            return rc;
        }
    }
    state->present = true;
    state->iface = *iface;
    if (state->has_previous) {
        state->rx_bps = nd_rate(state->previous.rx_bytes, iface->stats.rx_bytes, state->previous_ms, now_ms) * 8.0;
        state->tx_bps = nd_rate(state->previous.tx_bytes, iface->stats.tx_bytes, state->previous_ms, now_ms) * 8.0;
        state->rx_pps = nd_rate(state->previous.rx_packets, iface->stats.rx_packets, state->previous_ms, now_ms);
        state->tx_pps = nd_rate(state->previous.tx_packets, iface->stats.tx_packets, state->previous_ms, now_ms);
        state->rx_drop_rate = nd_rate(state->previous.rx_drops, iface->stats.rx_drops, state->previous_ms, now_ms);
        state->tx_drop_rate = nd_rate(state->previous.tx_drops, iface->stats.tx_drops, state->previous_ms, now_ms);
        state->rx_error_rate = nd_rate(state->previous.rx_errors, iface->stats.rx_errors, state->previous_ms, now_ms);
        state->tx_error_rate = nd_rate(state->previous.tx_errors, iface->stats.tx_errors, state->previous_ms, now_ms);
    }
    (void)lt_sample_add(state->rx_bps_history, now_ms, state->rx_bps);
    (void)lt_sample_add(state->tx_bps_history, now_ms, state->tx_bps);
    (void)lt_sample_add(state->rx_pps_history, now_ms, state->rx_pps);
    (void)lt_sample_add(state->tx_pps_history, now_ms, state->tx_pps);
    state->previous = iface->stats;
    state->previous_ms = now_ms;
    state->has_previous = true;
    return 0;
}

int nd_core_sample(nd_core_t *core)
{
    lt_net_snapshot_t snapshot;
    size_t i;
    int rc;

    if (core == NULL) {
        return -EINVAL;
    }
    for (i = 0u; i < core->iface_count; i++) {
        core->ifaces[i].present = false;
    }
    rc = lt_net_collect(&snapshot);
    if (rc != 0) {
        return rc;
    }
    core->snapshot = snapshot;
    for (i = 0u; i < snapshot.interface_count; i++) {
        if (nd_iface_allowed(core, snapshot.interfaces[i].name)) {
            rc = nd_update_iface_state(core, &snapshot.interfaces[i], snapshot.time_ms);
            if (rc != 0) {
                return rc;
            }
        }
    }
    if (core->has_proto_previous) {
        core->tcp_retrans_rate = nd_rate(core->previous_proto.tcp_retrans_segs,
                                         snapshot.proto.tcp_retrans_segs,
                                         core->previous_proto_ms,
                                         snapshot.time_ms);
    }
    core->previous_proto = snapshot.proto;
    core->previous_proto_ms = snapshot.time_ms;
    core->has_proto_previous = true;
    nd_sample_packets(core);
    return 0;
}

static double nd_util_pct(const nd_iface_state_t *state)
{
    double bps;

    if (state->iface.speed_mbps <= 0) {
        return 0.0;
    }
    bps = state->rx_bps > state->tx_bps ? state->rx_bps : state->tx_bps;
    return bps * 100.0 / ((double)state->iface.speed_mbps * 1000000.0);
}

static int nd_append_iface_json(const nd_iface_state_t *state, lt_buf_t *out)
{
    const lt_net_iface_t *iface = &state->iface;
    int rc;

    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", iface->name, false);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "present", state->present, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "ifindex", iface->ifindex, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "mtu", iface->mtu, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "carrier", iface->carrier, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "speed_mbps", iface->speed_mbps, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "operstate", iface->operstate, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "duplex", iface->duplex, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "mac", iface->mac, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "type", iface->type, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "driver", iface->driver, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "addresses", iface->addresses, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "default_route", iface->default_route, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "neighbors", iface->neighbors, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out,
        ",\"deep\":{\"rtnetlink\":\"unavailable\",\"ethtool_netlink\":\"unavailable\","
        "\"rmon\":\"unavailable\",\"pause\":\"unavailable\",\"fec\":\"unavailable\","
        "\"offload\":\"unavailable\",\"ring\":\"unavailable\",\"channels\":\"unavailable\"}");
    rc = rc != 0 ? rc : lt_buf_appendf(out,
        ",\"rx_bps\":%.2f,\"tx_bps\":%.2f,\"rx_pps\":%.2f,\"tx_pps\":%.2f,"
        "\"rx_drop_rate\":%.2f,\"tx_drop_rate\":%.2f,\"rx_error_rate\":%.2f,\"tx_error_rate\":%.2f,"
        "\"utilization_pct\":%.2f",
        state->rx_bps, state->tx_bps, state->rx_pps, state->tx_pps,
        state->rx_drop_rate, state->tx_drop_rate, state->rx_error_rate, state->tx_error_rate,
        nd_util_pct(state));
    rc = rc != 0 ? rc : lt_buf_appendf(out,
        ",\"stats\":{\"rx_bytes\":%" PRIu64 ",\"rx_packets\":%" PRIu64 ",\"rx_errors\":%" PRIu64 ",\"rx_drops\":%" PRIu64
        ",\"rx_fifo\":%" PRIu64 ",\"rx_frame\":%" PRIu64 ",\"rx_multicast\":%" PRIu64
        ",\"tx_bytes\":%" PRIu64 ",\"tx_packets\":%" PRIu64 ",\"tx_errors\":%" PRIu64 ",\"tx_drops\":%" PRIu64
        ",\"tx_fifo\":%" PRIu64 ",\"tx_colls\":%" PRIu64 ",\"tx_carrier\":%" PRIu64 "}",
        iface->stats.rx_bytes, iface->stats.rx_packets, iface->stats.rx_errors, iface->stats.rx_drops,
        iface->stats.rx_fifo, iface->stats.rx_frame, iface->stats.rx_multicast,
        iface->stats.tx_bytes, iface->stats.tx_packets, iface->stats.tx_errors, iface->stats.tx_drops,
        iface->stats.tx_fifo, iface->stats.tx_colls, iface->stats.tx_carrier);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int nd_append_history_json(const lt_sample_t *sample, uint32_t seconds, lt_buf_t *out)
{
    size_t i;
    bool comma = false;
    int64_t cutoff = 0;
    lt_sample_point_t latest;
    int rc = lt_buf_append_cstr(out, "[");

    if (seconds > 0u && lt_sample_latest(sample, &latest) == 0) {
        cutoff = latest.time_ms - (int64_t)seconds * 1000;
    }
    for (i = 0u; rc == 0 && i < lt_sample_count(sample); i++) {
        lt_sample_point_t point;
        if (lt_sample_get(sample, i, &point) != 0) {
            continue;
        }
        if (cutoff > 0 && point.time_ms < cutoff) {
            continue;
        }
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"t\":%" PRId64 ",\"v\":%.2f}", point.time_ms, point.value);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    return rc;
}

static const lt_sample_t *nd_metric_sample(const nd_iface_state_t *state, const char *metric)
{
    if (metric == NULL || strcmp(metric, "rx_bps") == 0) {
        return state->rx_bps_history;
    }
    if (strcmp(metric, "tx_bps") == 0) {
        return state->tx_bps_history;
    }
    if (strcmp(metric, "rx_pps") == 0) {
        return state->rx_pps_history;
    }
    if (strcmp(metric, "tx_pps") == 0) {
        return state->tx_pps_history;
    }
    return NULL;
}

static int nd_append_interfaces_array_json(const nd_core_t *core, lt_buf_t *out)
{
    size_t i;
    bool comma = false;
    int rc = lt_buf_append_cstr(out, "[");

    for (i = 0u; rc == 0 && i < core->iface_count; i++) {
        if (!core->ifaces[i].present) {
            continue;
        }
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : nd_append_iface_json(&core->ifaces[i], out);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    return rc;
}

int nd_core_interfaces_json(const nd_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"interfaces\":");
    rc = rc != 0 ? rc : nd_append_interfaces_array_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int nd_core_interface_json(const nd_core_t *core, const char *name, lt_buf_t *out)
{
    const nd_iface_state_t *state;

    if (core == NULL || name == NULL || out == NULL) {
        return -EINVAL;
    }
    state = nd_find_state_const(core, name);
    if (state == NULL || !state->present) {
        return -ENOENT;
    }
    return nd_append_iface_json(state, out);
}

int nd_core_history_json(const nd_core_t *core, const char *iface, const char *metric,
                         uint32_t seconds, lt_buf_t *out)
{
    const nd_iface_state_t *state;
    const lt_sample_t *sample;
    int rc;

    if (core == NULL || iface == NULL || out == NULL) {
        return -EINVAL;
    }
    state = nd_find_state_const(core, iface);
    if (state == NULL) {
        return -ENOENT;
    }
    sample = nd_metric_sample(state, metric);
    if (sample == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "iface", iface, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "metric", metric == NULL ? "rx_bps" : metric, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"points\":");
    rc = rc != 0 ? rc : nd_append_history_json(sample, seconds, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int nd_append_proto_json(const lt_net_proto_counters_t *proto, double retrans_rate, lt_buf_t *out)
{
    return lt_buf_appendf(out,
        "\"proto\":{\"tcp_active_opens\":%" PRIu64 ",\"tcp_passive_opens\":%" PRIu64
        ",\"tcp_attempt_fails\":%" PRIu64 ",\"tcp_estab_resets\":%" PRIu64
        ",\"tcp_curr_estab\":%" PRIu64 ",\"tcp_retrans_segs\":%" PRIu64
        ",\"tcp_retrans_rate\":%.2f,\"tcp_in_segs\":%" PRIu64 ",\"tcp_out_segs\":%" PRIu64
        ",\"udp_in_datagrams\":%" PRIu64 ",\"udp_no_ports\":%" PRIu64
        ",\"udp_in_errors\":%" PRIu64 ",\"udp_out_datagrams\":%" PRIu64
        ",\"ip_in_receives\":%" PRIu64 ",\"ip_out_requests\":%" PRIu64
        ",\"ip_in_discards\":%" PRIu64 ",\"ip_out_discards\":%" PRIu64 "}",
        proto->tcp_active_opens, proto->tcp_passive_opens,
        proto->tcp_attempt_fails, proto->tcp_estab_resets,
        proto->tcp_curr_estab, proto->tcp_retrans_segs,
        retrans_rate, proto->tcp_in_segs, proto->tcp_out_segs,
        proto->udp_in_datagrams, proto->udp_no_ports,
        proto->udp_in_errors, proto->udp_out_datagrams,
        proto->ip_in_receives, proto->ip_out_requests,
        proto->ip_in_discards, proto->ip_out_discards);
}

static int nd_append_system_json(const lt_net_snapshot_t *snapshot, lt_buf_t *out)
{
    return lt_buf_appendf(out,
        ",\"sockstat\":{\"sockets_used\":%" PRIu64 ",\"tcp_inuse\":%" PRIu64
        ",\"tcp_orphan\":%" PRIu64 ",\"tcp_tw\":%" PRIu64 ",\"tcp_alloc\":%" PRIu64
        ",\"udp_inuse\":%" PRIu64 ",\"raw_inuse\":%" PRIu64 ",\"frag_inuse\":%" PRIu64 "}"
        ",\"softnet\":{\"processed\":%" PRIu64 ",\"dropped\":%" PRIu64 ",\"squeezed\":%" PRIu64 "}",
        snapshot->sockstat.sockets_used, snapshot->sockstat.tcp_inuse,
        snapshot->sockstat.tcp_orphan, snapshot->sockstat.tcp_tw, snapshot->sockstat.tcp_alloc,
        snapshot->sockstat.udp_inuse, snapshot->sockstat.raw_inuse, snapshot->sockstat.frag_inuse,
        snapshot->softnet.processed, snapshot->softnet.dropped, snapshot->softnet.squeezed);
}

int nd_core_conntrack_json(const nd_core_t *core, lt_buf_t *out)
{
    const lt_net_conntrack_t *ct;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    ct = &core->snapshot.conntrack;
    return lt_buf_appendf(out,
        "{\"available\":%s,\"count\":%" PRIu64 ",\"max\":%" PRIu64
        ",\"tcp\":%" PRIu64 ",\"udp\":%" PRIu64 ",\"icmp\":%" PRIu64 ",\"other\":%" PRIu64 "}",
        ct->available ? "true" : "false", ct->count, ct->max,
        ct->tcp, ct->udp, ct->icmp, ct->other);
}

int nd_core_packet_sample_json(const nd_core_t *core, lt_buf_t *out)
{
    const lt_packet_sample_t *sample;
    size_t i;
    bool comma = false;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    sample = &core->packet_window;
    rc = lt_buf_appendf(out,
        "{\"enabled\":%s,\"available\":%s,\"error_code\":%d,\"packets\":%" PRIu64
        ",\"bytes\":%" PRIu64 ",\"l3\":{\"unknown\":%" PRIu64 ",\"ipv4\":%" PRIu64
        ",\"ipv6\":%" PRIu64 ",\"arp\":%" PRIu64 "},\"l4\":{\"unknown\":%" PRIu64
        ",\"tcp\":%" PRIu64 ",\"udp\":%" PRIu64 ",\"icmp\":%" PRIu64
        ",\"icmpv6\":%" PRIu64 "},\"talkers\":[",
        core->config.packet_sample ? "true" : "false",
        sample->available ? "true" : "false",
        core->packet_error,
        sample->packets,
        sample->bytes,
        sample->l3_counts[LT_PACKET_L3_UNKNOWN],
        sample->l3_counts[LT_PACKET_L3_IPV4],
        sample->l3_counts[LT_PACKET_L3_IPV6],
        sample->l3_counts[LT_PACKET_L3_ARP],
        sample->l4_counts[LT_PACKET_L4_UNKNOWN],
        sample->l4_counts[LT_PACKET_L4_TCP],
        sample->l4_counts[LT_PACKET_L4_UDP],
        sample->l4_counts[LT_PACKET_L4_ICMP],
        sample->l4_counts[LT_PACKET_L4_ICMPV6]);
    for (i = 0u; rc == 0 && i < sample->talker_count && i < core->config.top_n; i++) {
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "key", sample->talkers[i].key, false);
        rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"packets\":%" PRIu64 ",\"bytes\":%" PRIu64 "}",
                                           sample->talkers[i].packets, sample->talkers[i].bytes);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "],\"ports\":[");
    comma = false;
    for (i = 0u; rc == 0 && i < sample->port_count && i < core->config.top_n; i++) {
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "key", sample->ports[i].key, false);
        rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"packets\":%" PRIu64 ",\"bytes\":%" PRIu64 "}",
                                           sample->ports[i].packets, sample->ports[i].bytes);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

static int nd_append_alerts_json(const nd_core_t *core, lt_buf_t *out)
{
    size_t i;
    bool comma = false;
    int rc = lt_buf_append_cstr(out, ",\"alerts\":[");

    for (i = 0u; rc == 0 && i < core->iface_count; i++) {
        const nd_iface_state_t *state = &core->ifaces[i];
        double util;
        if (!state->present) {
            continue;
        }
        util = nd_util_pct(state);
        if (util >= core->config.warn_utilization_pct && core->config.warn_utilization_pct > 0.0) {
            if (comma) {
                rc = lt_buf_append_cstr(out, ",");
            }
            rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"level\":\"warn\",\"type\":\"utilization\",\"iface\":\"%s\",\"value\":%.2f}",
                                               state->name, util);
            comma = true;
        }
        if (state->rx_drop_rate + state->tx_drop_rate >= core->config.warn_drop_rate && core->config.warn_drop_rate > 0.0) {
            if (comma) {
                rc = lt_buf_append_cstr(out, ",");
            }
            rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"level\":\"warn\",\"type\":\"drops\",\"iface\":\"%s\",\"value\":%.2f}",
                                               state->name, state->rx_drop_rate + state->tx_drop_rate);
            comma = true;
        }
        if (state->rx_error_rate + state->tx_error_rate >= core->config.warn_error_rate && core->config.warn_error_rate > 0.0) {
            if (comma) {
                rc = lt_buf_append_cstr(out, ",");
            }
            rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"level\":\"warn\",\"type\":\"errors\",\"iface\":\"%s\",\"value\":%.2f}",
                                               state->name, state->rx_error_rate + state->tx_error_rate);
            comma = true;
        }
    }
    if (core->tcp_retrans_rate >= core->config.warn_retrans_rate && core->config.warn_retrans_rate > 0.0) {
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"level\":\"warn\",\"type\":\"tcp_retrans\",\"value\":%.2f}",
                                           core->tcp_retrans_rate);
        comma = true;
    }
    if (core->snapshot.conntrack.available && core->snapshot.conntrack.max > 0u &&
        ((double)core->snapshot.conntrack.count * 100.0 / (double)core->snapshot.conntrack.max) >= core->config.warn_conntrack_pct) {
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"level\":\"warn\",\"type\":\"conntrack\",\"value\":%.2f}",
                                           (double)core->snapshot.conntrack.count * 100.0 / (double)core->snapshot.conntrack.max);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    return rc;
}

int nd_core_snapshot_json(const nd_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", "netdashd", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "version", ND_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "time_ms", core->snapshot.time_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "sample_ms", core->config.sample_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "history_seconds", core->config.history_seconds, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"interfaces\":");
    rc = rc != 0 ? rc : nd_append_interfaces_array_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",");
    rc = rc != 0 ? rc : nd_append_proto_json(&core->snapshot.proto, core->tcp_retrans_rate, out);
    rc = rc != 0 ? rc : nd_append_system_json(&core->snapshot, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"conntrack\":");
    rc = rc != 0 ? rc : nd_core_conntrack_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"packet_sample\":");
    rc = rc != 0 ? rc : nd_core_packet_sample_json(core, out);
    rc = rc != 0 ? rc : nd_append_alerts_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int nd_parse_connection_file(const char *path, bool udp, nd_connection_summary_t *summary)
{
    char *buf = NULL;
    const char *cursor;
    int rc;

    buf = (char *)malloc(1024u * 1024u);
    if (buf == NULL) {
        return -ENOMEM;
    }
    rc = lt_net_read_file(path, buf, 1024u * 1024u, NULL);
    if (rc != 0) {
        free(buf);
        return rc;
    }
    cursor = buf;
    while (*cursor != '\0') {
        const char *nl = strchr(cursor, '\n');
        char line[512];
        char state[16] = "";
        size_t len = nl == NULL ? strlen(cursor) : (size_t)(nl - cursor);
        if (len >= sizeof(line)) {
            len = sizeof(line) - 1u;
        }
        memcpy(line, cursor, len);
        line[len] = '\0';
        if (sscanf(line, " %*d: %*64s %*64s %15s", state) == 1) {
            if (udp) {
                summary->udp_total++;
            } else {
                summary->tcp_total++;
                if (strcmp(state, "01") == 0) {
                    summary->tcp_established++;
                } else if (strcmp(state, "0A") == 0) {
                    summary->tcp_listen++;
                } else if (strcmp(state, "06") == 0) {
                    summary->tcp_time_wait++;
                } else if (strcmp(state, "08") == 0) {
                    summary->tcp_close_wait++;
                }
            }
        }
        if (nl == NULL) {
            break;
        }
        cursor = nl + 1;
    }
    free(buf);
    return 0;
}

int nd_core_connections_json(lt_buf_t *out)
{
    nd_connection_summary_t summary;
    char *buf = NULL;

    if (out == NULL) {
        return -EINVAL;
    }
    memset(&summary, 0, sizeof(summary));
    (void)nd_parse_connection_file("/proc/net/tcp", false, &summary);
    (void)nd_parse_connection_file("/proc/net/tcp6", false, &summary);
    (void)nd_parse_connection_file("/proc/net/udp", true, &summary);
    (void)nd_parse_connection_file("/proc/net/udp6", true, &summary);
    buf = (char *)malloc(1024u * 1024u);
    if (buf != NULL) {
        const char *cursor;
        if (lt_net_read_file("/proc/net/unix", buf, 1024u * 1024u, NULL) == 0) {
            cursor = buf;
            while ((cursor = strchr(cursor, '\n')) != NULL) {
                summary.unix_total++;
                cursor++;
            }
            if (summary.unix_total > 0u) {
                summary.unix_total--;
            }
        }
        free(buf);
    }
    return lt_buf_appendf(out,
        "{\"tcp_total\":%" PRIu64 ",\"tcp_established\":%" PRIu64
        ",\"tcp_listen\":%" PRIu64 ",\"tcp_time_wait\":%" PRIu64
        ",\"tcp_close_wait\":%" PRIu64 ",\"udp_total\":%" PRIu64 ",\"unix_total\":%" PRIu64 "}",
        summary.tcp_total, summary.tcp_established,
        summary.tcp_listen, summary.tcp_time_wait,
        summary.tcp_close_wait, summary.udp_total, summary.unix_total);
}

static bool nd_is_pid_name(const char *name)
{
    if (name == NULL || *name == '\0') {
        return false;
    }
    while (*name != '\0') {
        if (*name < '0' || *name > '9') {
            return false;
        }
        name++;
    }
    return true;
}

static uint64_t nd_count_pid_sockets(const char *pid_name, char *comm, size_t comm_size)
{
    char path[256];
    DIR *dir;
    struct dirent *ent;
    uint64_t sockets = 0u;

    (void)snprintf(path, sizeof(path), "/proc/%s/comm", pid_name);
    if (lt_net_read_file(path, comm, comm_size, NULL) != 0) {
        comm[0] = '\0';
    } else {
        size_t len = strlen(comm);
        while (len > 0u && (comm[len - 1u] == '\n' || comm[len - 1u] == '\r')) {
            comm[--len] = '\0';
        }
    }
    (void)snprintf(path, sizeof(path), "/proc/%s/fd", pid_name);
    dir = opendir(path);
    if (dir == NULL) {
        return 0u;
    }
    while ((ent = readdir(dir)) != NULL) {
        char fd_path[512];
        char target[256];
        ssize_t n;
        if (ent->d_name[0] == '.') {
            continue;
        }
        (void)snprintf(fd_path, sizeof(fd_path), "%s/%s", path, ent->d_name);
        n = readlink(fd_path, target, sizeof(target) - 1u);
        if (n > 0) {
            target[n] = '\0';
            if (strncmp(target, "socket:[", 8u) == 0) {
                sockets++;
            }
        }
    }
    closedir(dir);
    return sockets;
}

static void nd_insert_process(nd_process_count_t *top, size_t top_n, int pid,
                              const char *comm, uint64_t sockets)
{
    size_t pos;
    size_t i;

    if (sockets == 0u || top_n == 0u) {
        return;
    }
    for (pos = 0u; pos < top_n; pos++) {
        if (sockets > top[pos].sockets) {
            for (i = top_n - 1u; i > pos; i--) {
                top[i] = top[i - 1u];
            }
            top[pos].pid = pid;
            top[pos].sockets = sockets;
            nd_copy(top[pos].comm, sizeof(top[pos].comm), comm);
            return;
        }
    }
}

int nd_core_processes_json(uint32_t top_n, lt_buf_t *out)
{
    nd_process_count_t top[32];
    DIR *dir;
    struct dirent *ent;
    size_t limit = top_n == 0u ? 20u : top_n;
    size_t i;
    bool comma = false;
    int rc;

    if (out == NULL) {
        return -EINVAL;
    }
    if (limit > 32u) {
        limit = 32u;
    }
    memset(top, 0, sizeof(top));
    dir = opendir("/proc");
    if (dir != NULL) {
        while ((ent = readdir(dir)) != NULL) {
            char comm[128];
            uint64_t sockets;
            if (!nd_is_pid_name(ent->d_name)) {
                continue;
            }
            sockets = nd_count_pid_sockets(ent->d_name, comm, sizeof(comm));
            nd_insert_process(top, limit, atoi(ent->d_name), comm, sockets);
        }
        closedir(dir);
    }
    rc = lt_buf_append_cstr(out, "{\"processes\":[");
    for (i = 0u; rc == 0 && i < limit; i++) {
        if (top[i].sockets == 0u) {
            continue;
        }
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "pid", top[i].pid, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "comm", top[i].comm, true);
        rc = rc != 0 ? rc : lt_json_append_key_int(out, "sockets", (int64_t)top[i].sockets, true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}
