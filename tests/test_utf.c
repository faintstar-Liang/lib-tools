#include <tools/hex.h>
#include <tools/utf.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    unsigned char utf16[64];
    char hex[128];
    lt_buf_t *buf = NULL;
    size_t len = 0u;
    size_t units = 0u;
    const char *cursor = "\xe4\xbd\xa0";
    uint32_t cp = 0u;

    CHECK(lt_utf8_next(&cursor, &cp) == 0);
    CHECK(cp == 0x4f60u);
    CHECK(lt_utf8_to_utf16be("你好", LT_UTF_STRICT, utf16, sizeof(utf16), &len, &units) == 0);
    CHECK(len == 4u);
    CHECK(units == 2u);
    CHECK(lt_hex_encode(utf16, len, true, hex, sizeof(hex)) == 0);
    CHECK(strcmp(hex, "4F60597D") == 0);
    CHECK(lt_buf_new(64u, &buf) == 0);
    CHECK(lt_utf16be_to_utf8(utf16, len, LT_UTF_STRICT, buf, &units) == 0);
    CHECK(strcmp(lt_buf_data(buf), "你好") == 0);
    CHECK(units == 2u);
    lt_buf_clear(buf);
    CHECK(lt_utf8_to_utf16be("\xf0\x9f\x98\x80", LT_UTF_STRICT, utf16, sizeof(utf16), &len, &units) == 0);
    CHECK(len == 4u);
    CHECK(units == 2u);
    CHECK(lt_utf16be_to_utf8(utf16, len, LT_UTF_STRICT, buf, &units) == 0);
    CHECK(strcmp(lt_buf_data(buf), "\xf0\x9f\x98\x80") == 0);
    CHECK(lt_utf8_count_utf16_units("A你", LT_UTF_STRICT, &units) == 0);
    CHECK(units == 2u);
    lt_buf_free(buf);
    return 0;
}
