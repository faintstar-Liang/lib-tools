#ifndef LT_HTTP_CLIENT_H
#define LT_HTTP_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_HTTP_CLIENT_TEXT 512

typedef struct lt_http_url {
    char scheme[16];
    char host[256];
    uint16_t port;
    char path[1024];
} lt_http_url_t;

typedef struct lt_http_client_result {
    bool available;
    int error_code;
    int status;
    int64_t dns_ms;
    int64_t connect_ms;
    int64_t first_byte_ms;
    int64_t total_ms;
    uint64_t bytes_read;
    char final_url[LT_HTTP_CLIENT_TEXT];
    char summary[LT_HTTP_CLIENT_TEXT];
} lt_http_client_result_t;

LT_API int lt_http_client_parse_url(const char *url, lt_http_url_t *out);
LT_API int lt_http_client_request(const char *method, const char *url, uint32_t timeout_ms,
                                  size_t body_limit, lt_http_client_result_t *out);
LT_API int lt_http_client_fetch(const char *url, uint32_t timeout_ms, size_t body_limit,
                                lt_buf_t *out_body, lt_http_client_result_t *out_result);

#ifdef __cplusplus
}
#endif

#endif
