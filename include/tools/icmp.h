#ifndef LT_ICMP_H
#define LT_ICMP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_icmp_result {
    bool available;
    bool received;
    int family;
    int error_code;
    int64_t rtt_ms;
    char responder[128];
} lt_icmp_result_t;

LT_API uint16_t lt_icmp_checksum(const void *data, size_t len);
LT_API int lt_icmp_echo_once(const char *target, int family, uint16_t ident, uint16_t seq,
                             size_t payload_size, uint32_t timeout_ms, lt_icmp_result_t *out);

#ifdef __cplusplus
}
#endif

#endif
