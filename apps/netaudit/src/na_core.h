#ifndef NA_CORE_H
#define NA_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/flow.h>
#include <tools/net.h>
#include <tools/packet.h>
#include <tools/proto.h>

#define NA_VERSION "0.1.0"
#define NA_MAX_EVENTS 256
#define NA_MAX_FINDINGS 128
#define NA_MAX_SCAN_SOURCES 64
#define NA_MAX_SCAN_PORTS 32
#define NA_TEXT_LEN 256
#define NA_LONG_TEXT_LEN 768

typedef enum na_severity {
    NA_SEV_INFO = 0,
    NA_SEV_LOW = 1,
    NA_SEV_MEDIUM = 2,
    NA_SEV_HIGH = 3,
    NA_SEV_CRITICAL = 4
} na_severity_t;

typedef struct na_config {
    uint32_t flow_idle_ms;
    uint32_t top_n;
    uint32_t max_events;
    uint32_t max_findings;
    double warn_conntrack_pct;
} na_config_t;

typedef struct na_event {
    uint64_t id;
    int64_t time_ms;
    na_severity_t severity;
    lt_packet_hook_t hook;
    lt_packet_stage_t stage;
    char rule[64];
    char title[NA_TEXT_LEN];
    char flow_key[LT_FLOW_KEY_LEN];
    char evidence[NA_LONG_TEXT_LEN];
    char recommendation[NA_TEXT_LEN];
    char proto[NA_LONG_TEXT_LEN];
} na_event_t;

typedef struct na_finding {
    bool used;
    char id[64];
    na_severity_t severity;
    lt_packet_hook_t hook;
    char rule[64];
    char title[NA_TEXT_LEN];
    char flow_key[LT_FLOW_KEY_LEN];
    char evidence[NA_LONG_TEXT_LEN];
    char recommendation[NA_TEXT_LEN];
    char confidence[32];
    uint64_t count;
    int64_t first_seen_ms;
    int64_t last_seen_ms;
} na_finding_t;

typedef struct na_scan_source {
    char src[64];
    uint16_t ports[NA_MAX_SCAN_PORTS];
    size_t port_count;
    int64_t first_ms;
    int64_t last_ms;
    bool alerted;
} na_scan_source_t;

typedef struct na_core {
    na_config_t config;
    lt_flow_table_t flows;
    na_event_t events[NA_MAX_EVENTS];
    size_t event_count;
    size_t event_next;
    uint64_t event_sequence;
    na_finding_t findings[NA_MAX_FINDINGS];
    size_t finding_count;
    na_scan_source_t scans[NA_MAX_SCAN_SOURCES];
    uint64_t packets;
    uint64_t bytes;
    uint64_t hook_counts[5];
    uint64_t proto_counts[4];
    int64_t started_ms;
    lt_net_snapshot_t last_net;
    bool has_net;
} na_core_t;

void na_config_defaults(na_config_t *config);
int na_core_init(na_core_t *core, const na_config_t *config);
void na_core_free(na_core_t *core);
int na_core_ingest_packet(na_core_t *core, const lt_packet_info_t *packet,
                          const void *data, size_t len);
int na_core_sample_system(na_core_t *core);
size_t na_core_expire(na_core_t *core, int64_t now_ms);
const char *na_severity_name(na_severity_t severity);
int na_severity_from_name(const char *name, na_severity_t *out);
int na_core_health_json(const na_core_t *core, lt_buf_t *out);
int na_core_capabilities_json(lt_buf_t *out);
int na_core_snapshot_json(const na_core_t *core, lt_buf_t *out);
int na_core_flows_json(const na_core_t *core, const char *hook, size_t limit, lt_buf_t *out);
int na_core_events_json(const na_core_t *core, const char *severity, size_t limit, lt_buf_t *out);
int na_core_findings_json(const na_core_t *core, lt_buf_t *out);
int na_core_report_json(const na_core_t *core, lt_buf_t *out);
int na_core_report_html(const na_core_t *core, lt_buf_t *out);

#endif
