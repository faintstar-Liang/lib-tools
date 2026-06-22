#include <tools/sse.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static int ends_with(const char *s, const char *suffix)
{
    size_t ls = strlen(s);
    size_t lsuf = strlen(suffix);

    return ls >= lsuf && strcmp(s + ls - lsuf, suffix) == 0;
}

static int contains(const char *hay, const char *needle)
{
    return strstr(hay, needle) != NULL;
}

int main(void)
{
    lt_buf_t *buf = NULL;
    const char *data;
    size_t size;

    CHECK(lt_buf_new(0u, &buf) == 0);

    /* headers: default status 200, ends with blank line */
    CHECK(lt_sse_append_headers(buf, 200, NULL) == 0);
    data = lt_buf_data(buf);
    size = lt_buf_size(buf);
    CHECK(contains(data, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(data, "Content-Type: text/event-stream; charset=utf-8\r\n"));
    CHECK(contains(data, "Cache-Control: no-cache\r\n"));
    CHECK(ends_with(data, "\r\n\r\n"));
    CHECK(size == strlen(data));

    /* simple event with only data */
    lt_buf_clear(buf);
    CHECK(lt_sse_append_event(buf, NULL, NULL, "hello") == 0);
    data = lt_buf_data(buf);
    CHECK(strcmp(data, "data: hello\n\n") == 0);

    /* event with event name and id */
    lt_buf_clear(buf);
    CHECK(lt_sse_append_event(buf, "alert", "42", "boom") == 0);
    data = lt_buf_data(buf);
    CHECK(strcmp(data, "event: alert\nid: 42\ndata: boom\n\n") == 0);

    /* multi-line data: each line gets its own "data:" prefix */
    lt_buf_clear(buf);
    CHECK(lt_sse_append_event(buf, NULL, NULL, "line1\nline2\nline3") == 0);
    data = lt_buf_data(buf);
    CHECK(strcmp(data, "data: line1\ndata: line2\ndata: line3\n\n") == 0);

    /* trailing newline in data produces a trailing empty data line */
    lt_buf_clear(buf);
    CHECK(lt_sse_append_event(buf, NULL, NULL, "x\n") == 0);
    data = lt_buf_data(buf);
    CHECK(strcmp(data, "data: x\ndata:\n\n") == 0);

    /* empty data still produces a data field */
    lt_buf_clear(buf);
    CHECK(lt_sse_append_event(buf, NULL, NULL, "") == 0);
    data = lt_buf_data(buf);
    CHECK(strcmp(data, "data:\n\n") == 0);

    /* binary-safe variant: payload with embedded NUL survives framing */
    {
        const unsigned char payload[] = {'a', '\0', 'b', '\n', 'c'};
        char expected[] = "data: a\0b\ndata: c\n\n";
        lt_buf_clear(buf);
        CHECK(lt_sse_append_event_n(buf, NULL, NULL, payload, sizeof(payload)) == 0);
        data = lt_buf_data(buf);
        size = lt_buf_size(buf);
        CHECK(size == sizeof(expected) - 1u);
        CHECK(memcmp(data, expected, size) == 0);
    }

    /* heartbeat comment */
    lt_buf_clear(buf);
    CHECK(lt_sse_append_heartbeat(buf) == 0);
    data = lt_buf_data(buf);
    CHECK(strcmp(data, ": \n\n") == 0);

    /* extra headers are emitted verbatim before the blank line */
    lt_buf_clear(buf);
    CHECK(lt_sse_append_headers(buf, 200, "X-Acus: 1\r\nAccess-Control-Allow-Origin: *\r\n") == 0);
    data = lt_buf_data(buf);
    CHECK(contains(data, "X-Acus: 1\r\n"));
    CHECK(contains(data, "Access-Control-Allow-Origin: *\r\n"));
    CHECK(ends_with(data, "\r\n\r\n"));

    /* NULL/invalid args */
    CHECK(lt_sse_append_headers(NULL, 200, NULL) == -22);
    CHECK(lt_sse_append_event(NULL, NULL, NULL, "x") == -22);
    CHECK(lt_sse_append_heartbeat(NULL) == -22);

    lt_buf_free(buf);
    return 0;
}
