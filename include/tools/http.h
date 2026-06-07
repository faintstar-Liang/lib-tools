#ifndef LT_HTTP_H
#define LT_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_HTTP_MAX_HEADERS 32

typedef struct lt_http_header {
    char name[64];
    char value[512];
} lt_http_header_t;

typedef struct lt_http_request {
    char method[16];
    char target[1024];
    char path[1024];
    char query[1024];
    char version[16];
    lt_http_header_t headers[LT_HTTP_MAX_HEADERS];
    size_t header_count;
    size_t body_offset;
    size_t body_length;
} lt_http_request_t;

typedef struct lt_http_range {
    bool present;
    uint64_t start;
    uint64_t end;
    uint64_t length;
} lt_http_range_t;

LT_API void lt_http_request_init(lt_http_request_t *request);
LT_API int lt_http_parse_request(const char *data, size_t len, lt_http_request_t *out_request, size_t *out_consumed);
LT_API const char *lt_http_get_header(const lt_http_request_t *request, const char *name);
LT_API int lt_http_parse_range(const char *header, uint64_t total_size, lt_http_range_t *out_range);
LT_API int lt_http_get_u64_header(const lt_http_request_t *request, const char *name, uint64_t *out_value);
LT_API const char *lt_http_status_reason(int status);
LT_API int lt_http_append_response_head(lt_buf_t *buf, int status, const char *content_type,
                                        uint64_t content_length, const char *extra_headers);
LT_API int lt_http_append_no_body(lt_buf_t *buf, int status, const char *extra_headers);
LT_API int lt_http_append_error(lt_buf_t *buf, int status, const char *message);
LT_API int lt_http_url_decode(const char *input, char *out, size_t out_size);
LT_API int lt_http_query_get(const char *query, const char *key, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif
