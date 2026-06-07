#include <tools/tls.h>

#include <errno.h>
#include <stddef.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    lt_tls_result_t result;

    CHECK(lt_tls_probe(NULL, 443u, NULL, NULL, 1u, &result) == -EINVAL);
    CHECK(lt_tls_probe("example.com", 0u, NULL, NULL, 1u, &result) == -EINVAL);
#ifndef NETPROBE_ENABLE_OPENSSL
    CHECK(lt_tls_probe("example.com", 443u, "example.com", "h2,http/1.1", 1u, &result) == -ENOTSUP);
    CHECK(!result.available);
    CHECK(result.error_code == ENOTSUP);
#endif
    return 0;
}
