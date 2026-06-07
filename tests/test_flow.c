#include <tools/flow.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static void fill_packet(lt_packet_info_t *packet, uint16_t dst_port, int64_t time_ms)
{
    memset(packet, 0, sizeof(*packet));
    packet->hook = LT_PACKET_HOOK_FORWARD;
    packet->stage = LT_PACKET_STAGE_PRE;
    packet->l3 = LT_PACKET_L3_IPV4;
    packet->l4 = LT_PACKET_L4_TCP;
    packet->ip_proto = 6u;
    packet->src_port = 12345u;
    packet->dst_port = dst_port;
    packet->packet_len = 60u;
    packet->tcp_flags = 0x02u;
    packet->time_ms = time_ms;
    (void)snprintf(packet->src, sizeof(packet->src), "%s", "192.0.2.10");
    (void)snprintf(packet->dst, sizeof(packet->dst), "%s", "198.51.100.20");
}

int main(void)
{
    lt_flow_table_t table;
    lt_packet_info_t packet;
    lt_flow_t *flow = NULL;
    lt_flow_top_t top[4];
    char key[LT_FLOW_KEY_LEN];

    lt_flow_table_init(&table);
    fill_packet(&packet, 80u, 1000);
    CHECK(lt_flow_table_add_packet(&table, &packet, &flow) == 0);
    CHECK(flow != NULL);
    CHECK(table.count == 1u);
    CHECK(flow->packets == 1u);
    CHECK(flow->bytes == 60u);
    CHECK(strstr(flow->key_text, "forward/pre/tcp") != NULL);
    CHECK(lt_flow_key_string(&flow->key, key, sizeof(key)) == 0);
    CHECK(strcmp(key, flow->key_text) == 0);
    CHECK(lt_flow_table_add_packet(&table, &packet, &flow) == 0);
    CHECK(table.count == 1u);
    CHECK(flow->packets == 2u);
    fill_packet(&packet, 443u, 2000);
    CHECK(lt_flow_table_add_packet(&table, &packet, NULL) == 0);
    CHECK(table.count == 2u);
    CHECK(lt_flow_table_top(&table, top, 4u) == 2u);
    CHECK(top[0].bytes >= top[1].bytes);
    CHECK(lt_flow_table_expire(&table, 70000, 60000) >= 1u);
    return 0;
}
