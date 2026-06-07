#include <tools/icmp.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    const char text[] = "123456789";
    lt_icmp_result_t result;

    CHECK(lt_icmp_checksum(text, strlen(text)) == 0xf62au);
    CHECK(lt_icmp_echo_once(NULL, 0, 1u, 1u, 56u, 1u, &result) == -22);
    CHECK(lt_icmp_echo_once("127.0.0.1", 0, 1u, 1u, 257u, 1u, &result) == -22);
    return 0;
}
