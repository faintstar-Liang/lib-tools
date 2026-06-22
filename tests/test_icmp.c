#include <tools/icmp.h>

#include <errno.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    const char text[] = "123456789";
    lt_icmp_result_t result;

    CHECK(lt_icmp_checksum(text, strlen(text)) == 0xf62au);
    /* echo_once validates inputs first (returns -EINVAL on bad args) on every
     * platform. Off Linux the actual socket path is a stub that reports
     * -ENOTSUP, so accept either for the "would proceed" cases. */
    CHECK(lt_icmp_echo_once(NULL, 0, 1u, 1u, 56u, 1u, &result) == -EINVAL);
    {
        int echo_rc = lt_icmp_echo_once("127.0.0.1", 0, 1u, 1u, 257u, 1u, &result);
        CHECK(echo_rc == -EINVAL || echo_rc == -ENOTSUP);
    }
    return 0;
}
