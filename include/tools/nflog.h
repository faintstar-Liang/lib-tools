#ifndef LT_NFLOG_H
#define LT_NFLOG_H

#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>
#include <tools/packet.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_NFLOG_PREFIX_LEN 64
#define LT_NFLOG_PAYLOAD_MAX 2048

typedef struct lt_nflog_packet {
    uint16_t group;
    uint8_t nf_hook;
    lt_packet_hook_t hook;
    lt_packet_stage_t stage;
    int ifindex_in;
    int ifindex_out;
    char prefix[LT_NFLOG_PREFIX_LEN];
    unsigned char payload[LT_NFLOG_PAYLOAD_MAX];
    size_t payload_len;
    lt_packet_info_t info;
} lt_nflog_packet_t;

typedef struct lt_nflog lt_nflog_t;

LT_API int lt_nflog_open(uint16_t group, uint32_t snaplen, lt_nflog_t **out_log);
LT_API void lt_nflog_free(lt_nflog_t *log);
LT_API int lt_nflog_fd(const lt_nflog_t *log);
LT_API int lt_nflog_recv(lt_nflog_t *log, lt_nflog_packet_t *out_packet);
LT_API int lt_nflog_parse_message(const void *data, size_t len, lt_nflog_packet_t *out_packet);
LT_API lt_packet_hook_t lt_nflog_hook_from_prefix(const char *prefix);
LT_API lt_packet_stage_t lt_nflog_stage_from_prefix(const char *prefix);

#ifdef __cplusplus
}
#endif

#endif
