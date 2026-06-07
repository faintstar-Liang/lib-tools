#ifndef LT_ADDR_H
#define LT_ADDR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_ADDR_HOST_LEN 256
#define LT_ADDR_TEXT_LEN 128
#define LT_ADDR_MAX_PORTS 1024

typedef struct lt_addr_hostport {
    char host[LT_ADDR_HOST_LEN];
    uint16_t port;
} lt_addr_hostport_t;

typedef struct lt_addr_port_list {
    uint16_t ports[LT_ADDR_MAX_PORTS];
    size_t count;
} lt_addr_port_list_t;

typedef struct lt_addr_cidr {
    int family;
    char text[LT_ADDR_TEXT_LEN];
    uint8_t prefix;
    uint32_t network_v4;
    uint32_t broadcast_v4;
    uint32_t next_v4;
} lt_addr_cidr_t;

LT_API int lt_addr_parse_hostport(const char *text, uint16_t default_port, lt_addr_hostport_t *out);
LT_API int lt_addr_parse_ports(const char *text, lt_addr_port_list_t *out);
LT_API int lt_addr_parse_cidr(const char *text, lt_addr_cidr_t *out);
LT_API int lt_addr_cidr_next(lt_addr_cidr_t *cidr, char *out, size_t out_size);
LT_API int lt_addr_reverse_name(const char *ip, char *out, size_t out_size);
LT_API bool lt_addr_is_private(const char *ip);

#ifdef __cplusplus
}
#endif

#endif
