#include <tools/gsm7.h>
#include <tools/hex.h>

#include <errno.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    unsigned char septets[64];
    unsigned char packed[64];
    char hex[128];
    lt_buf_t *buf = NULL;
    size_t count = 0u;
    size_t len = 0u;

    CHECK(lt_gsm7_text_to_septets("hello", septets, sizeof(septets), &count) == 0);
    CHECK(count == 5u);
    CHECK(lt_gsm7_pack(septets, count, 0u, packed, sizeof(packed), &len) == 0);
    CHECK(len == 5u);
    CHECK(lt_hex_encode(packed, len, true, hex, sizeof(hex)) == 0);
    CHECK(strcmp(hex, "E8329BFD06") == 0);
    memset(septets, 0, sizeof(septets));
    CHECK(lt_gsm7_unpack(packed, len, count, 0u, septets, sizeof(septets)) == 0);
    CHECK(lt_buf_new(64u, &buf) == 0);
    CHECK(lt_gsm7_septets_to_text(septets, count, buf) == 0);
    CHECK(strcmp(lt_buf_data(buf), "hello") == 0);
    lt_buf_clear(buf);
    CHECK(lt_gsm7_text_to_septets("^{}[]\\~|€", septets, sizeof(septets), &count) == 0);
    CHECK(count == 18u);
    CHECK(lt_gsm7_septets_to_text(septets, count, buf) == 0);
    CHECK(strcmp(lt_buf_data(buf), "^{}[]\\~|€") == 0);
    CHECK(lt_gsm7_can_encode("你好", &count) == -EILSEQ);
    lt_buf_free(buf);
    return 0;
}
