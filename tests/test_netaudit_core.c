#include "na_core.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static void make_tcp_packet(lt_packet_info_t *packet, uint16_t dst_port, uint8_t flags, int64_t time_ms)
{
    memset(packet, 0, sizeof(*packet));
    packet->hook = LT_PACKET_HOOK_INPUT;
    packet->stage = LT_PACKET_STAGE_PRE;
    packet->direction = LT_PACKET_DIR_IN;
    packet->l3 = LT_PACKET_L3_IPV4;
    packet->l4 = LT_PACKET_L4_TCP;
    packet->ip_proto = 6u;
    packet->src_port = 40000u;
    packet->dst_port = dst_port;
    packet->tcp_flags = flags;
    packet->packet_len = 60u;
    packet->captured_len = 60u;
    packet->payload_offset = 0u;
    packet->payload_len = 0u;
    packet->time_ms = time_ms;
    (void)snprintf(packet->src, sizeof(packet->src), "%s", "198.51.100.10");
    (void)snprintf(packet->dst, sizeof(packet->dst), "%s", "192.0.2.1");
}

int main(void)
{
    static const unsigned char http[] =
        "GET /status HTTP/1.1\r\nHost: device.local\r\n\r\n";
    na_core_t core;
    lt_packet_info_t packet;
    lt_buf_t *json = NULL;
    size_t i;

    CHECK(na_core_init(&core, NULL) == 0);
    CHECK(lt_buf_new(262144u, &json) == 0);

    make_tcp_packet(&packet, 23u, 0x02u, 1000);
    CHECK(na_core_ingest_packet(&core, &packet, NULL, 0u) == 0);
    CHECK(core.flows.count == 1u);
    CHECK(core.event_count >= 1u);
    CHECK(core.finding_count >= 1u);

    make_tcp_packet(&packet, 80u, 0x18u, 2000);
    packet.payload_offset = 0u;
    packet.payload_len = strlen((const char *)http);
    CHECK(na_core_ingest_packet(&core, &packet, http, strlen((const char *)http)) == 0);
    CHECK(core.proto_counts[LT_PROTO_KIND_HTTP] == 1u);

    for (i = 0u; i < 8u; i++) {
        make_tcp_packet(&packet, (uint16_t)(1000u + i), 0x02u, 3000 + (int64_t)i);
        CHECK(na_core_ingest_packet(&core, &packet, NULL, 0u) == 0);
    }
    CHECK(core.event_count >= 3u);

    CHECK(na_core_snapshot_json(&core, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"netaudit\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"findings\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "Telnet service exposed") != NULL);
    lt_buf_clear(json);
    CHECK(na_core_flows_json(&core, "input", 16u, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"flows\"") != NULL);
    lt_buf_clear(json);
    CHECK(na_core_events_json(&core, "medium", 16u, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"events\"") != NULL);
    lt_buf_clear(json);
    CHECK(na_core_report_html(&core, json) == 0);
    CHECK(strstr(lt_buf_data(json), "netaudit report") != NULL);

    lt_buf_free(json);
    na_core_free(&core);
    return 0;
}
