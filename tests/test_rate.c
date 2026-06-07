#include <tools/rate.h>

#include <errno.h>
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    lt_rate_t rate;

    CHECK(lt_rate_init(&rate, 2.0, 1.0, 1000) == 0);
    CHECK(lt_rate_allow(&rate, 1.0, 1000) == 0);
    CHECK(lt_rate_allow(&rate, 1.0, 1000) == 0);
    CHECK(lt_rate_allow(&rate, 1.0, 1000) == -EAGAIN);
    CHECK(lt_rate_allow(&rate, 1.0, 1500) == -EAGAIN);
    CHECK(lt_rate_allow(&rate, 1.0, 2000) == 0);
    lt_rate_refill(&rate, 10000);
    CHECK(lt_rate_tokens(&rate) <= 2.0);
    CHECK(lt_rate_init(NULL, 2.0, 1.0, 0) == -EINVAL);
    CHECK(lt_rate_allow(&rate, 3.0, 10000) == -EINVAL);
    return 0;
}
