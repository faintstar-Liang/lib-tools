#ifndef LT_TRACE_H
#define LT_TRACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_TRACE_MAX_HOPS 64

typedef enum lt_trace_method {
    LT_TRACE_UDP = 0,
    LT_TRACE_ICMP = 1,
    LT_TRACE_TCP = 2
} lt_trace_method_t;

typedef struct lt_trace_hop {
    uint8_t ttl;
    bool reached;
    int error_code;
    int64_t rtt_ms;
    char address[128];
} lt_trace_hop_t;

typedef struct lt_trace_result {
    lt_trace_method_t method;
    size_t hop_count;
    lt_trace_hop_t hops[LT_TRACE_MAX_HOPS];
} lt_trace_result_t;

LT_API const char *lt_trace_method_name(lt_trace_method_t method);
LT_API lt_trace_method_t lt_trace_method_from_name(const char *name);
LT_API int lt_trace_probe(const char *target, lt_trace_method_t method, uint16_t port,
                          uint8_t max_hops, uint32_t timeout_ms, lt_trace_result_t *out);

#ifdef __cplusplus
}
#endif

#endif
