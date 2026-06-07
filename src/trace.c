#include <tools/trace.h>

#include <strings.h>
#include <string.h>
#include <errno.h>

const char *lt_trace_method_name(lt_trace_method_t method)
{
    switch (method) {
    case LT_TRACE_ICMP:
        return "icmp";
    case LT_TRACE_TCP:
        return "tcp";
    case LT_TRACE_UDP:
    default:
        return "udp";
    }
}

lt_trace_method_t lt_trace_method_from_name(const char *name)
{
    if (name != NULL && strcasecmp(name, "icmp") == 0) {
        return LT_TRACE_ICMP;
    }
    if (name != NULL && strcasecmp(name, "tcp") == 0) {
        return LT_TRACE_TCP;
    }
    return LT_TRACE_UDP;
}

int lt_trace_probe(const char *target, lt_trace_method_t method, uint16_t port,
                   uint8_t max_hops, uint32_t timeout_ms, lt_trace_result_t *out)
{
    (void)target;
    (void)port;
    (void)timeout_ms;
    if (out == NULL || max_hops == 0u || max_hops > LT_TRACE_MAX_HOPS) {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    out->method = method;
    out->hop_count = 1u;
    out->hops[0].ttl = 1u;
    out->hops[0].error_code = ENOTSUP;
    return -ENOTSUP;
}
