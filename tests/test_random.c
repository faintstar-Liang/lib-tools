#include <tools/random.h>

#include <ctype.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    unsigned char bytes[16];
    char hex[17];
    size_t i;

    CHECK(lt_random_bytes(NULL, 1u) == -22);
    CHECK(lt_random_bytes(NULL, 0u) == 0);
    CHECK(lt_random_bytes(bytes, sizeof(bytes)) == 0);
    CHECK(lt_random_hex(NULL, sizeof(hex), 8u) == -22);
    CHECK(lt_random_hex(hex, 8u, 8u) == -28);
    CHECK(lt_random_hex(hex, sizeof(hex), 8u) == 0);
    CHECK(strlen(hex) == 16u);
    for (i = 0u; i < 16u; i++) {
        CHECK(isxdigit((unsigned char)hex[i]));
        CHECK(hex[i] == (char)tolower((unsigned char)hex[i]));
    }
    CHECK(hex[16] == '\0');
    return 0;
}
