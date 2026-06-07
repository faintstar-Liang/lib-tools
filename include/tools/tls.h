#ifndef LT_TLS_H
#define LT_TLS_H

#include <stdbool.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_tls_result {
    bool available;
    bool verified;
    int error_code;
    int64_t handshake_ms;
    char protocol[64];
    char cipher[128];
    char subject[512];
    char issuer[512];
    char not_before[64];
    char not_after[64];
    char alpn[64];
} lt_tls_result_t;

LT_API int lt_tls_probe(const char *host, uint16_t port, const char *sni,
                        const char *alpn, uint32_t timeout_ms, lt_tls_result_t *out);

#ifdef __cplusplus
}
#endif

#endif
