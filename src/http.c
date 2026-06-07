#include <tools/http.h>

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *lt_memmem_crlfcrlf(const char *data, size_t len)
{
    size_t i;

    if (data == NULL || len < 4u) {
        return NULL;
    }
    for (i = 0u; i + 3u < len; i++) {
        if (data[i] == '\r' && data[i + 1u] == '\n' && data[i + 2u] == '\r' && data[i + 3u] == '\n') {
            return data + i;
        }
    }
    return NULL;
}

static int lt_copy_token(char *dst, size_t dst_size, const char *start, size_t len)
{
    if (dst == NULL || dst_size == 0u || start == NULL || len >= dst_size) {
        return -ENOSPC;
    }
    memcpy(dst, start, len);
    dst[len] = '\0';
    return 0;
}

static char *lt_trim_inplace(char *text)
{
    char *end;

    while (*text != '\0' && isspace((unsigned char)*text)) {
        text++;
    }
    end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) {
        end--;
        *end = '\0';
    }
    return text;
}

void lt_http_request_init(lt_http_request_t *request)
{
    if (request != NULL) {
        memset(request, 0, sizeof(*request));
    }
}

int lt_http_parse_request(const char *data, size_t len, lt_http_request_t *out_request, size_t *out_consumed)
{
    const char *head_end;
    const char *line_start;
    const char *line_end;
    const char *sp1;
    const char *sp2;
    char target[sizeof(out_request->target)];
    size_t header_len;

    if (data == NULL || out_request == NULL) {
        return -EINVAL;
    }

    lt_http_request_init(out_request);
    head_end = lt_memmem_crlfcrlf(data, len);
    if (head_end == NULL) {
        return -EAGAIN;
    }
    header_len = (size_t)(head_end - data) + 4u;

    line_start = data;
    line_end = strstr(line_start, "\r\n");
    if (line_end == NULL || line_end > head_end) {
        return -EINVAL;
    }
    sp1 = memchr(line_start, ' ', (size_t)(line_end - line_start));
    if (sp1 == NULL) {
        return -EINVAL;
    }
    sp2 = memchr(sp1 + 1, ' ', (size_t)(line_end - sp1 - 1));
    if (sp2 == NULL) {
        return -EINVAL;
    }

    if (lt_copy_token(out_request->method, sizeof(out_request->method), line_start, (size_t)(sp1 - line_start)) != 0 ||
        lt_copy_token(target, sizeof(target), sp1 + 1, (size_t)(sp2 - sp1 - 1)) != 0 ||
        lt_copy_token(out_request->version, sizeof(out_request->version), sp2 + 1, (size_t)(line_end - sp2 - 1)) != 0) {
        return -ENOSPC;
    }
    (void)lt_copy_token(out_request->target, sizeof(out_request->target), target, strlen(target));

    {
        const char *q = strchr(target, '?');
        if (q != NULL) {
            if (lt_copy_token(out_request->path, sizeof(out_request->path), target, (size_t)(q - target)) != 0 ||
                lt_copy_token(out_request->query, sizeof(out_request->query), q + 1, strlen(q + 1)) != 0) {
                return -ENOSPC;
            }
        } else if (lt_copy_token(out_request->path, sizeof(out_request->path), target, strlen(target)) != 0) {
            return -ENOSPC;
        }
    }

    line_start = line_end + 2;
    while (line_start < head_end) {
        char line[640];
        char *colon;
        char *name;
        char *value;
        size_t line_len;

        line_end = strstr(line_start, "\r\n");
        if (line_end == NULL || line_end > head_end) {
            return -EINVAL;
        }
        line_len = (size_t)(line_end - line_start);
        if (line_len >= sizeof(line)) {
            return -ENOSPC;
        }
        memcpy(line, line_start, line_len);
        line[line_len] = '\0';

        colon = strchr(line, ':');
        if (colon == NULL) {
            return -EINVAL;
        }
        *colon = '\0';
        name = lt_trim_inplace(line);
        value = lt_trim_inplace(colon + 1);
        if (out_request->header_count >= LT_HTTP_MAX_HEADERS) {
            return -ENOSPC;
        }
        if (lt_copy_token(out_request->headers[out_request->header_count].name,
                          sizeof(out_request->headers[out_request->header_count].name),
                          name, strlen(name)) != 0 ||
            lt_copy_token(out_request->headers[out_request->header_count].value,
                          sizeof(out_request->headers[out_request->header_count].value),
                          value, strlen(value)) != 0) {
            return -ENOSPC;
        }
        out_request->header_count++;
        line_start = line_end + 2;
    }

    out_request->body_offset = header_len;
    out_request->body_length = 0u;
    {
        const char *content_length = lt_http_get_header(out_request, "Content-Length");
        if (content_length != NULL) {
            char *end = NULL;
            unsigned long parsed = strtoul(content_length, &end, 10);
            if (end == content_length || *end != '\0') {
                return -EINVAL;
            }
            out_request->body_length = (size_t)parsed;
            if (len < header_len + out_request->body_length) {
                return -EAGAIN;
            }
        }
    }

    if (out_consumed != NULL) {
        *out_consumed = header_len + out_request->body_length;
    }
    return 0;
}

const char *lt_http_get_header(const lt_http_request_t *request, const char *name)
{
    size_t i;

    if (request == NULL || name == NULL) {
        return NULL;
    }
    for (i = 0u; i < request->header_count; i++) {
        if (strcasecmp(request->headers[i].name, name) == 0) {
            return request->headers[i].value;
        }
    }
    return NULL;
}

int lt_http_parse_range(const char *header, uint64_t total_size, lt_http_range_t *out_range)
{
    const char *p;
    char *end = NULL;
    uint64_t start;
    uint64_t finish;

    if (out_range == NULL) {
        return -EINVAL;
    }
    memset(out_range, 0, sizeof(*out_range));
    if (header == NULL || *header == '\0') {
        return 0;
    }
    if (strncmp(header, "bytes=", 6u) != 0 || total_size == 0u) {
        return -EINVAL;
    }
    p = header + 6;
    if (*p == '-') {
        uint64_t suffix;
        p++;
        suffix = strtoull(p, &end, 10);
        if (end == p || *end != '\0' || suffix == 0u) {
            return -EINVAL;
        }
        if (suffix > total_size) {
            suffix = total_size;
        }
        start = total_size - suffix;
        finish = total_size - 1u;
    } else {
        start = strtoull(p, &end, 10);
        if (end == p || *end != '-') {
            return -EINVAL;
        }
        p = end + 1;
        if (*p == '\0') {
            finish = total_size - 1u;
        } else {
            finish = strtoull(p, &end, 10);
            if (end == p || *end != '\0') {
                return -EINVAL;
            }
        }
    }
    if (start >= total_size || finish < start) {
        return -ERANGE;
    }
    if (finish >= total_size) {
        finish = total_size - 1u;
    }
    out_range->present = true;
    out_range->start = start;
    out_range->end = finish;
    out_range->length = finish - start + 1u;
    return 0;
}

int lt_http_get_u64_header(const lt_http_request_t *request, const char *name, uint64_t *out_value)
{
    const char *value;
    char *end = NULL;
    unsigned long long parsed;

    if (request == NULL || name == NULL || out_value == NULL) {
        return -EINVAL;
    }
    value = lt_http_get_header(request, name);
    if (value == NULL) {
        return -ENOENT;
    }
    parsed = strtoull(value, &end, 10);
    if (end == value || *end != '\0') {
        return -EINVAL;
    }
    *out_value = (uint64_t)parsed;
    return 0;
}

const char *lt_http_status_reason(int status)
{
    switch (status) {
    case 101:
        return "Switching Protocols";
    case 200:
        return "OK";
    case 201:
        return "Created";
    case 206:
        return "Partial Content";
    case 302:
        return "Found";
    case 204:
        return "No Content";
    case 400:
        return "Bad Request";
    case 403:
        return "Forbidden";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 413:
        return "Payload Too Large";
    case 416:
        return "Range Not Satisfiable";
    case 500:
        return "Internal Server Error";
    case 501:
        return "Not Implemented";
    default:
        return "OK";
    }
}

int lt_http_append_response_head(lt_buf_t *buf, int status, const char *content_type,
                                 uint64_t content_length, const char *extra_headers)
{
    int rc;

    if (buf == NULL) {
        return -EINVAL;
    }
    if (content_type == NULL) {
        content_type = "application/octet-stream";
    }
    rc = lt_buf_appendf(buf,
                        "HTTP/1.1 %d %s\r\n"
                        "Content-Type: %s\r\n"
                        "Content-Length: %llu\r\n"
                        "Connection: close\r\n",
                        status, lt_http_status_reason(status), content_type,
                        (unsigned long long)content_length);
    if (rc != 0) {
        return rc;
    }
    if (extra_headers != NULL && extra_headers[0] != '\0') {
        rc = lt_buf_append_cstr(buf, extra_headers);
        if (rc != 0) {
            return rc;
        }
    }
    return lt_buf_append_cstr(buf, "\r\n");
}

int lt_http_append_no_body(lt_buf_t *buf, int status, const char *extra_headers)
{
    return lt_http_append_response_head(buf, status, "text/plain", 0u, extra_headers);
}

int lt_http_append_error(lt_buf_t *buf, int status, const char *message)
{
    char body[512];
    int len;
    int rc;

    if (message == NULL) {
        message = lt_http_status_reason(status);
    }
    len = snprintf(body, sizeof(body), "{\"error\":\"%s\"}\n", message);
    if (len < 0 || (size_t)len >= sizeof(body)) {
        return -EINVAL;
    }
    rc = lt_http_append_response_head(buf, status, "application/json; charset=utf-8", (uint64_t)len, NULL);
    if (rc != 0) {
        return rc;
    }
    return lt_buf_append(buf, body, (size_t)len);
}

static int lt_hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

int lt_http_url_decode(const char *input, char *out, size_t out_size)
{
    size_t len = 0u;

    if (input == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    while (*input != '\0') {
        char c = *input++;
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            int hi;
            int lo;
            if (input[0] == '\0' || input[1] == '\0') {
                return -EINVAL;
            }
            hi = lt_hex_value(input[0]);
            lo = lt_hex_value(input[1]);
            if (hi < 0 || lo < 0) {
                return -EINVAL;
            }
            c = (char)((hi << 4) | lo);
            input += 2;
        }
        if (len + 1u >= out_size) {
            return -ENOSPC;
        }
        out[len++] = c;
    }
    out[len] = '\0';
    return 0;
}

int lt_http_query_get(const char *query, const char *key, char *out, size_t out_size)
{
    const char *p;
    size_t key_len;

    if (query == NULL || key == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    key_len = strlen(key);
    p = query;
    while (*p != '\0') {
        const char *start = p;
        const char *amp = strchr(start, '&');
        const char *eq;
        size_t part_len = amp == NULL ? strlen(start) : (size_t)(amp - start);

        eq = memchr(start, '=', part_len);
        if (eq != NULL && (size_t)(eq - start) == key_len && strncmp(start, key, key_len) == 0) {
            char encoded[1024];
            size_t value_len = part_len - (size_t)(eq - start) - 1u;
            if (value_len >= sizeof(encoded)) {
                return -ENOSPC;
            }
            memcpy(encoded, eq + 1, value_len);
            encoded[value_len] = '\0';
            return lt_http_url_decode(encoded, out, out_size);
        }
        if (amp == NULL) {
            break;
        }
        p = amp + 1;
    }
    return -ENOENT;
}
