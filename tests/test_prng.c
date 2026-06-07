#include <tools/prng.h>

#include <errno.h>
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    lt_prng_t a;
    lt_prng_t b;
    uint32_t value;
    double f;
    int i;

    lt_prng_seed(&a, 1234u);
    lt_prng_seed(&b, 1234u);
    for (i = 0; i < 16; i++) {
        CHECK(lt_prng_u32(&a) == lt_prng_u32(&b));
    }

    CHECK(lt_prng_range(&a, 3u, 7u, &value) == 0);
    CHECK(value >= 3u && value < 7u);
    CHECK(lt_prng_range(&a, 7u, 7u, &value) == -EINVAL);
    CHECK(lt_prng_float01(&a, &f) == 0);
    CHECK(f >= 0.0 && f < 1.0);
    CHECK(lt_prng_float01(NULL, &f) == -EINVAL);
    return 0;
}
