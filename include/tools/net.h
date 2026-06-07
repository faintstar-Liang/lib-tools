#ifndef LT_NET_H
#define LT_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_NET_MAX_INTERFACES 64
#define LT_NET_NAME_LEN 64
#define LT_NET_TEXT_LEN 128
#define LT_NET_LONG_TEXT_LEN 512

typedef struct lt_net_iface_stats {
    uint64_t rx_bytes;
    uint64_t rx_packets;
    uint64_t rx_errors;
    uint64_t rx_drops;
    uint64_t rx_fifo;
    uint64_t rx_frame;
    uint64_t rx_compressed;
    uint64_t rx_multicast;
    uint64_t tx_bytes;
    uint64_t tx_packets;
    uint64_t tx_errors;
    uint64_t tx_drops;
    uint64_t tx_fifo;
    uint64_t tx_colls;
    uint64_t tx_carrier;
    uint64_t tx_compressed;
} lt_net_iface_stats_t;

typedef struct lt_net_iface {
    char name[LT_NET_NAME_LEN];
    int ifindex;
    int mtu;
    int carrier;
    int speed_mbps;
    char operstate[LT_NET_TEXT_LEN];
    char duplex[LT_NET_TEXT_LEN];
    char mac[LT_NET_TEXT_LEN];
    char type[LT_NET_TEXT_LEN];
    char driver[LT_NET_TEXT_LEN];
    char addresses[LT_NET_LONG_TEXT_LEN];
    char default_route[LT_NET_TEXT_LEN];
    char neighbors[LT_NET_LONG_TEXT_LEN];
    lt_net_iface_stats_t stats;
} lt_net_iface_t;

typedef struct lt_net_proto_counters {
    uint64_t tcp_active_opens;
    uint64_t tcp_passive_opens;
    uint64_t tcp_attempt_fails;
    uint64_t tcp_estab_resets;
    uint64_t tcp_curr_estab;
    uint64_t tcp_retrans_segs;
    uint64_t tcp_in_segs;
    uint64_t tcp_out_segs;
    uint64_t udp_in_datagrams;
    uint64_t udp_no_ports;
    uint64_t udp_in_errors;
    uint64_t udp_out_datagrams;
    uint64_t ip_in_receives;
    uint64_t ip_out_requests;
    uint64_t ip_in_discards;
    uint64_t ip_out_discards;
} lt_net_proto_counters_t;

typedef struct lt_net_sockstat {
    uint64_t tcp_inuse;
    uint64_t tcp_orphan;
    uint64_t tcp_tw;
    uint64_t tcp_alloc;
    uint64_t udp_inuse;
    uint64_t raw_inuse;
    uint64_t frag_inuse;
    uint64_t sockets_used;
} lt_net_sockstat_t;

typedef struct lt_net_softnet {
    uint64_t processed;
    uint64_t dropped;
    uint64_t squeezed;
} lt_net_softnet_t;

typedef struct lt_net_conntrack {
    bool available;
    uint64_t count;
    uint64_t max;
    uint64_t tcp;
    uint64_t udp;
    uint64_t icmp;
    uint64_t other;
} lt_net_conntrack_t;

typedef struct lt_net_snapshot {
    int64_t time_ms;
    lt_net_iface_t interfaces[LT_NET_MAX_INTERFACES];
    size_t interface_count;
    lt_net_proto_counters_t proto;
    lt_net_sockstat_t sockstat;
    lt_net_softnet_t softnet;
    lt_net_conntrack_t conntrack;
} lt_net_snapshot_t;

LT_API void lt_net_snapshot_init(lt_net_snapshot_t *snapshot);
LT_API int lt_net_parse_proc_net_dev(const char *text, lt_net_snapshot_t *snapshot);
LT_API int lt_net_parse_snmp(const char *text, lt_net_proto_counters_t *out_proto);
LT_API int lt_net_parse_sockstat(const char *text, lt_net_sockstat_t *out_sockstat);
LT_API int lt_net_parse_softnet_stat(const char *text, lt_net_softnet_t *out_softnet);
LT_API int lt_net_parse_conntrack_count(const char *count_text, const char *max_text,
                                        lt_net_conntrack_t *out_conntrack);
LT_API int lt_net_parse_nf_conntrack(const char *text, lt_net_conntrack_t *conntrack);
LT_API int lt_net_collect(lt_net_snapshot_t *out_snapshot);
LT_API int lt_net_read_file(const char *path, char *out, size_t out_size, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif
