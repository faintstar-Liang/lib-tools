#include <tools/base64.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    char out[64];
    unsigned char decoded[64];
    size_t len = 0u;

    CHECK(lt_base64_encoded_size(5u) == 9u);
    CHECK(lt_base64_encode("hello", 5u, out, sizeof(out)) == 0);
    CHECK(strcmp(out, "aGVsbG8=") == 0);
    CHECK(lt_base64_decode(out, decoded, sizeof(decoded), &len) == 0);
    CHECK(len == 5u);
    CHECK(memcmp(decoded, "hello", 5u) == 0);
    CHECK(lt_base64_decode("AQIDAA==", decoded, sizeof(decoded), &len) == 0);
    CHECK(len == 4u);
    CHECK(decoded[0] == 1u && decoded[1] == 2u && decoded[2] == 3u && decoded[3] == 0u);
    CHECK(lt_base64_decode("bad?", decoded, sizeof(decoded), &len) == -22);
    return 0;
}
