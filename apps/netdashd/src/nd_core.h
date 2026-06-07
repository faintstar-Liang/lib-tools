#ifndef ND_CORE_H
#define ND_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/net.h>
#include <tools/packet.h>
#include <tools/sample.h>

#define ND_VERSION "0.1.0"
#define ND_MAX_IFACES LT_NET_MAX_INTERFACES
#define ND_MAX_NAME LT_NET_NAME_LEN
#define ND_MAX_ALERTS 32

typedef struct nd_iface_state {
    char name[ND_MAX_NAME];
    bool present;
    bool has_previous;
    lt_net_iface_t iface;
    lt_net_iface_stats_t previous;
    int64_t previous_ms;
    double rx_bps;
    double tx_bps;
    double rx_pps;
    double tx_pps;
    double rx_drop_rate;
    double tx_drop_rate;
    double rx_error_rate;
    double tx_error_rate;
    lt_sample_t *rx_bps_history;
    lt_sample_t *tx_bps_history;
    lt_sample_t *rx_pps_history;
    lt_sample_t *tx_pps_history;
} nd_iface_state_t;

typedef struct nd_config {
    uint32_t sample_ms;
    uint32_t history_seconds;
    char include_ifaces[256];
    char exclude_ifaces[256];
    bool packet_sample;
    char packet_ifaces[256];
    uint32_t packet_snaplen;
    uint32_t packet_max_per_tick;
    uint32_t top_n;
    double warn_utilization_pct;
    double warn_drop_rate;
    double warn_error_rate;
    double warn_retrans_rate;
    double warn_conntrack_pct;
} nd_config_t;

typedef struct nd_core {
    nd_config_t config;
    lt_net_snapshot_t snapshot;
    nd_iface_state_t ifaces[ND_MAX_IFACES];
    size_t iface_count;
    bool has_proto_previous;
    lt_net_proto_counters_t previous_proto;
    int64_t previous_proto_ms;
    double tcp_retrans_rate;
    lt_packet_sampler_t *packet_sampler;
    lt_packet_sample_t packet_window;
    int packet_error;
} nd_core_t;

void nd_config_defaults(nd_config_t *config);
int nd_core_init(nd_core_t *core, const nd_config_t *config);
void nd_core_free(nd_core_t *core);
int nd_core_sample(nd_core_t *core);
int nd_core_snapshot_json(const nd_core_t *core, lt_buf_t *out);
int nd_core_interfaces_json(const nd_core_t *core, lt_buf_t *out);
int nd_core_interface_json(const nd_core_t *core, const char *name, lt_buf_t *out);
int nd_core_history_json(const nd_core_t *core, const char *iface, const char *metric,
                         uint32_t seconds, lt_buf_t *out);
int nd_core_connections_json(lt_buf_t *out);
int nd_core_processes_json(uint32_t top_n, lt_buf_t *out);
int nd_core_conntrack_json(const nd_core_t *core, lt_buf_t *out);
int nd_core_packet_sample_json(const nd_core_t *core, lt_buf_t *out);

#endif
