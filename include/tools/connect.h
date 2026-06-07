#ifndef LT_CONNECT_H
#define LT_CONNECT_H

#include <stdbool.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_connect_result {
    bool connected;
    int error_code;
    int family;
    int64_t dns_ms;
    int64_t connect_ms;
    int64_t total_ms;
    char local_addr[128];
    char peer_addr[128];
} lt_connect_result_t;

LT_API int lt_connect_timed(const char *host, uint16_t port, uint32_t timeout_ms,
                            lt_connect_result_t *out);

#ifdef __cplusplus
}
#endif

#endif
