#include <tools/sse.h>

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static int lt_sse_valid_buf(const lt_buf_t *buf)
{
    return buf == NULL ? -EINVAL : 0;
}

static int lt_sse_append_field_line(lt_buf_t *buf, const char *field, const char *value)
{
    int rc;

    if (value == NULL) {
        return 0;
    }
    rc = lt_buf_append_cstr(buf, field);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(buf, value);
    if (rc != 0) {
        return rc;
    }
    return lt_buf_append(buf, "\n", 1u);
}

static int lt_sse_append_data_lines(lt_buf_t *buf, const char *data, size_t len)
{
    size_t line_start = 0u;
    size_t i;
    bool saw_any = false;

    for (i = 0u; i < len; i++) {
        if (data[i] == '\n') {
            int rc = lt_buf_append_cstr(buf, "data: ");
            if (rc != 0) {
                return rc;
            }
            if (i > line_start) {
                rc = lt_buf_append(buf, data + line_start, i - line_start);
                if (rc != 0) {
                    return rc;
                }
            }
            rc = lt_buf_append(buf, "\n", 1u);
            if (rc != 0) {
                return rc;
            }
            line_start = i + 1u;
            saw_any = true;
        }
    }

    if (line_start < len) {
        /* trailing content after the last newline */
        int rc = lt_buf_append_cstr(buf, "data: ");
        if (rc != 0) {
            return rc;
        }
        rc = lt_buf_append(buf, data + line_start, len - line_start);
        if (rc != 0) {
            return rc;
        }
        rc = lt_buf_append(buf, "\n", 1u);
        if (rc != 0) {
            return rc;
        }
        saw_any = true;
    } else if (saw_any && len > 0u) {
        /* input ended with a newline: emit the implicit final empty line so
         * receivers can reconstruct the original trailing blank line. */
        int rc = lt_buf_append_cstr(buf, "data:\n");
        if (rc != 0) {
            return rc;
        }
    }

    if (!saw_any) {
        /* empty payload still emits a data field per SSE spec */
        return lt_buf_append_cstr(buf, "data:\n");
    }
    return 0;
}

int lt_sse_append_headers(lt_buf_t *buf, int status, const char *extra_headers)
{
    int rc;

    rc = lt_sse_valid_buf(buf);
    if (rc != 0) {
        return rc;
    }
    if (status <= 0) {
        status = 200;
    }

    rc = lt_buf_appendf(buf, "HTTP/1.1 %d %s\r\n", status,
                        status == 200 ? "OK" : "Streaming");
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(buf,
                            "Content-Type: text/event-stream; charset=utf-8\r\n"
                            "Cache-Control: no-cache\r\n"
                            "Connection: keep-alive\r\n");
    if (rc != 0) {
        return rc;
    }
    if (extra_headers != NULL) {
        rc = lt_buf_append_cstr(buf, extra_headers);
        if (rc != 0) {
            return rc;
        }
    }
    return lt_buf_append(buf, "\r\n", 2u);
}

int lt_sse_append_event(lt_buf_t *buf, const char *event, const char *id,
                        const char *data)
{
    if (data == NULL) {
        data = "";
    }
    return lt_sse_append_event_n(buf, event, id, data, strlen(data));
}

int lt_sse_append_event_n(lt_buf_t *buf, const char *event, const char *id,
                          const void *data, size_t len)
{
    int rc;

    rc = lt_sse_valid_buf(buf);
    if (rc != 0) {
        return rc;
    }
    if (data == NULL && len > 0u) {
        return -EINVAL;
    }
    if (data == NULL) {
        data = "";
        len = 0u;
    }

    rc = lt_sse_append_field_line(buf, "event: ", event);
    if (rc != 0) {
        return rc;
    }
    rc = lt_sse_append_field_line(buf, "id: ", id);
    if (rc != 0) {
        return rc;
    }
    rc = lt_sse_append_data_lines(buf, (const char *)data, len);
    if (rc != 0) {
        return rc;
    }
    /* terminate the frame so the client dispatches it */
    return lt_buf_append(buf, "\n", 1u);
}

int lt_sse_append_heartbeat(lt_buf_t *buf)
{
    int rc;

    rc = lt_sse_valid_buf(buf);
    if (rc != 0) {
        return rc;
    }
    return lt_buf_append_cstr(buf, ": \n\n");
}
