#ifndef LT_PROTO_H
#define LT_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>
#include <tools/packet.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum lt_proto_kind {
    LT_PROTO_KIND_UNKNOWN = 0,
    LT_PROTO_KIND_DNS = 1,
    LT_PROTO_KIND_HTTP = 2,
    LT_PROTO_KIND_TLS = 3
} lt_proto_kind_t;

typedef struct lt_proto_info {
    lt_proto_kind_t kind;
    char summary[512];
    bool dns_response;
    char dns_name[256];
    char dns_type[16];
    char http_method[16];
    char http_host[256];
    char http_path[256];
    char tls_sni[256];
    char tls_alpn[128];
    char tls_version[32];
} lt_proto_info_t;

LT_API const char *lt_proto_kind_name(lt_proto_kind_t kind);
LT_API void lt_proto_info_init(lt_proto_info_t *info);
LT_API int lt_proto_parse(const lt_packet_info_t *packet, const void *data, size_t len,
                          lt_proto_info_t *out_info);

#ifdef __cplusplus
}
#endif

#endif
