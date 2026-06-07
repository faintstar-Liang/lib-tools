#ifndef LT_PACKET_H
#define LT_PACKET_H

#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum lt_packet_l3 {
    LT_PACKET_L3_UNKNOWN = 0,
    LT_PACKET_L3_IPV4 = 1,
    LT_PACKET_L3_IPV6 = 2,
    LT_PACKET_L3_ARP = 3
} lt_packet_l3_t;

typedef enum lt_packet_l4 {
    LT_PACKET_L4_UNKNOWN = 0,
    LT_PACKET_L4_TCP = 1,
    LT_PACKET_L4_UDP = 2,
    LT_PACKET_L4_ICMP = 3,
    LT_PACKET_L4_ICMPV6 = 4
} lt_packet_l4_t;

typedef enum lt_packet_hook {
    LT_PACKET_HOOK_UNKNOWN = 0,
    LT_PACKET_HOOK_PACKET = 1,
    LT_PACKET_HOOK_INPUT = 2,
    LT_PACKET_HOOK_FORWARD = 3,
    LT_PACKET_HOOK_OUTPUT = 4
} lt_packet_hook_t;

typedef enum lt_packet_stage {
    LT_PACKET_STAGE_UNKNOWN = 0,
    LT_PACKET_STAGE_PRE = 1,
    LT_PACKET_STAGE_POST = 2
} lt_packet_stage_t;

typedef enum lt_packet_direction {
    LT_PACKET_DIR_UNKNOWN = 0,
    LT_PACKET_DIR_IN = 1,
    LT_PACKET_DIR_OUT = 2
} lt_packet_direction_t;

typedef struct lt_packet_info {
    lt_packet_l3_t l3;
    lt_packet_l4_t l4;
    lt_packet_hook_t hook;
    lt_packet_stage_t stage;
    lt_packet_direction_t direction;
    uint16_t ethertype;
    uint16_t vlan_id;
    uint16_t outer_vlan_id;
    uint8_t ip_proto;
    uint8_t tcp_flags;
    uint8_t icmp_type;
    uint8_t icmp_code;
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t packet_len;
    uint16_t captured_len;
    size_t l2_offset;
    size_t l3_offset;
    size_t l4_offset;
    size_t payload_offset;
    size_t payload_len;
    int ifindex;
    char iface[64];
    char src[64];
    char dst[64];
    int64_t time_ms;
} lt_packet_info_t;

typedef struct lt_packet_top {
    char key[128];
    uint64_t packets;
    uint64_t bytes;
} lt_packet_top_t;

typedef struct lt_packet_sample {
    int available;
    int error_code;
    uint64_t packets;
    uint64_t bytes;
    uint64_t l3_counts[4];
    uint64_t l4_counts[5];
    lt_packet_top_t talkers[32];
    size_t talker_count;
    lt_packet_top_t ports[32];
    size_t port_count;
} lt_packet_sample_t;

typedef struct lt_packet_sampler lt_packet_sampler_t;
typedef void (*lt_packet_sample_cb)(const lt_packet_info_t *info, const void *data,
                                    size_t len, void *user_data);

LT_API int lt_packet_classify(const void *data, size_t len, lt_packet_info_t *out_info);
LT_API int lt_packet_classify_l3(const void *data, size_t len, lt_packet_info_t *out_info);
LT_API const char *lt_packet_l3_name(lt_packet_l3_t l3);
LT_API const char *lt_packet_l4_name(lt_packet_l4_t l4);
LT_API const char *lt_packet_hook_name(lt_packet_hook_t hook);
LT_API const char *lt_packet_stage_name(lt_packet_stage_t stage);
LT_API const char *lt_packet_direction_name(lt_packet_direction_t direction);
LT_API void lt_packet_sample_init(lt_packet_sample_t *sample);
LT_API int lt_packet_sample_add(lt_packet_sample_t *sample, const lt_packet_info_t *info);
LT_API int lt_packet_sampler_open(const char *iface, size_t snaplen, lt_packet_sampler_t **out_sampler);
LT_API void lt_packet_sampler_free(lt_packet_sampler_t *sampler);
LT_API void lt_packet_sampler_reset(lt_packet_sampler_t *sampler);
LT_API int lt_packet_sampler_poll(lt_packet_sampler_t *sampler, uint32_t max_packets);
LT_API int lt_packet_sampler_poll_cb(lt_packet_sampler_t *sampler, uint32_t max_packets,
                                     lt_packet_sample_cb callback, void *user_data);
LT_API int lt_packet_sampler_snapshot(const lt_packet_sampler_t *sampler, lt_packet_sample_t *out_sample);

#ifdef __cplusplus
}
#endif

#endif
