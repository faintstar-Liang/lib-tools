#include <tools/http.h>

#include <errno.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    const char request_text[] =
        "GET /api/search?q=hello%20world HTTP/1.1\r\n"
        "Host: example\r\n"
        "Range: bytes=10-19\r\n"
        "Upload-Offset: 42\r\n"
        "\r\n";
    lt_http_request_t request;
    lt_http_range_t range;
    size_t consumed = 0u;
    char query[64];
    lt_buf_t *buf = NULL;

    CHECK(lt_http_parse_request(request_text, strlen(request_text), &request, &consumed) == 0);
    CHECK(consumed == strlen(request_text));
    CHECK(strcmp(request.method, "GET") == 0);
    CHECK(strcmp(request.path, "/api/search") == 0);
    CHECK(lt_http_query_get(request.query, "q", query, sizeof(query)) == 0);
    CHECK(strcmp(query, "hello world") == 0);
    CHECK(strcmp(lt_http_get_header(&request, "range"), "bytes=10-19") == 0);
    CHECK(lt_http_get_u64_header(&request, "Upload-Offset", (uint64_t *)&range.start) == 0);
    CHECK(range.start == 42u);
    CHECK(lt_http_parse_range("bytes=10-19", 100u, &range) == 0);
    CHECK(range.present && range.start == 10u && range.end == 19u && range.length == 10u);
    CHECK(lt_http_parse_range("bytes=-5", 100u, &range) == 0);
    CHECK(range.start == 95u && range.end == 99u);
    CHECK(lt_http_parse_range("bytes=200-300", 100u, &range) == -ERANGE);
    CHECK(lt_buf_new(0u, &buf) == 0);
    CHECK(lt_http_append_response_head(buf, 200, "text/plain", 2u, "X-Test: yes\r\n") == 0);
    CHECK(strstr(lt_buf_data(buf), "HTTP/1.1 200 OK") != NULL);
    lt_buf_clear(buf);
    CHECK(lt_http_append_no_body(buf, 204, "Upload-Offset: 42\r\n") == 0);
    CHECK(strstr(lt_buf_data(buf), "HTTP/1.1 204 No Content") != NULL);
    lt_buf_free(buf);
    return 0;
}
