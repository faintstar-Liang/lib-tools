#include <tools/domain.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    char out[LT_DOMAIN_NAME_LEN];

    CHECK(lt_domain_normalize("  Ads.Example.COM. ", out, sizeof(out)) == 0);
    CHECK(strcmp(out, "ads.example.com") == 0);
    CHECK(lt_domain_normalize("-bad.example", out, sizeof(out)) == -22);
    CHECK(lt_domain_normalize("bad..example", out, sizeof(out)) == -22);
    CHECK(lt_domain_is_suffix("ads.example.com", "example.com"));
    CHECK(lt_domain_is_suffix("example.com", "example.com"));
    CHECK(!lt_domain_is_suffix("badexample.com", "example.com"));
    CHECK(lt_domain_is_subdomain("ads.example.com", "example.com"));
    CHECK(!lt_domain_is_subdomain("example.com", "example.com"));
    return 0;
}
