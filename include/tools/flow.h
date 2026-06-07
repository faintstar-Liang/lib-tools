#ifndef LT_FLOW_H
#define LT_FLOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>
#include <tools/packet.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_FLOW_MAX_FLOWS 512
#define LT_FLOW_KEY_LEN 192
#define LT_FLOW_ADDR_LEN 64

typedef struct lt_flow_key {
    lt_packet_hook_t hook;
    lt_packet_stage_t stage;
    lt_packet_l3_t l3;
    lt_packet_l4_t l4;
    char src[LT_FLOW_ADDR_LEN];
    char dst[LT_FLOW_ADDR_LEN];
    uint16_t src_port;
    uint16_t dst_port;
    uint8_t ip_proto;
} lt_flow_key_t;

typedef struct lt_flow {
    bool used;
    lt_flow_key_t key;
    char key_text[LT_FLOW_KEY_LEN];
    uint64_t packets;
    uint64_t bytes;
    uint8_t tcp_flags;
    int64_t first_ms;
    int64_t last_ms;
} lt_flow_t;

typedef struct lt_flow_table {
    lt_flow_t flows[LT_FLOW_MAX_FLOWS];
    size_t count;
    uint64_t dropped_flows;
} lt_flow_table_t;

typedef struct lt_flow_top {
    char key[LT_FLOW_KEY_LEN];
    uint64_t packets;
    uint64_t bytes;
} lt_flow_top_t;

LT_API void lt_flow_table_init(lt_flow_table_t *table);
LT_API int lt_flow_key_from_packet(const lt_packet_info_t *packet, lt_flow_key_t *out_key);
LT_API int lt_flow_key_string(const lt_flow_key_t *key, char *out, size_t out_size);
LT_API int lt_flow_table_add_packet(lt_flow_table_t *table, const lt_packet_info_t *packet,
                                    lt_flow_t **out_flow);
LT_API size_t lt_flow_table_expire(lt_flow_table_t *table, int64_t now_ms, int64_t idle_ms);
LT_API size_t lt_flow_table_top(const lt_flow_table_t *table, lt_flow_top_t *out_top,
                                size_t max_top);

#ifdef __cplusplus
}
#endif

#endif
