#include <tools/hex.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    const unsigned char data[] = {0x00, 0x12, 0xab, 0xff};
    char text[128];
    unsigned char decoded[8];
    size_t len = 0u;

    CHECK(lt_hex_encode(data, sizeof(data), false, text, sizeof(text)) == 0);
    CHECK(strcmp(text, "0012abff") == 0);
    CHECK(lt_hex_encode(data, sizeof(data), true, text, sizeof(text)) == 0);
    CHECK(strcmp(text, "0012ABFF") == 0);
    CHECK(lt_hex_decode("00 12:ab-ff", decoded, sizeof(decoded), &len) == 0);
    CHECK(len == sizeof(data));
    CHECK(memcmp(decoded, data, sizeof(data)) == 0);
    CHECK(lt_hex_printable("A\nB", 3u, text, sizeof(text)) == 0);
    CHECK(strcmp(text, "A.B") == 0);
    CHECK(lt_hex_dump_line(data, sizeof(data), 0u, text, sizeof(text)) == 0);
    CHECK(strstr(text, "00 12 ab ff") != NULL);
    return 0;
}
