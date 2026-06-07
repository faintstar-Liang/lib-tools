#include <tools/cache.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    lt_cache_t *cache = NULL;
    char out[16];
    size_t len = 0u;

    CHECK(lt_cache_new(2u, &cache) == 0);
    CHECK(lt_cache_put(cache, "a", "one", 4u, 1000, 100) == 0);
    CHECK(lt_cache_get(cache, "a", out, sizeof(out), &len, 200) == 0);
    CHECK(len == 4u && strcmp(out, "one") == 0);
    CHECK(lt_cache_get(cache, "a", out, sizeof(out), &len, 1200) == -2);
    CHECK(lt_cache_put(cache, "a", "one", 4u, 1000, 1200) == 0);
    CHECK(lt_cache_put(cache, "b", "two", 4u, 1000, 1200) == 0);
    CHECK(lt_cache_put(cache, "c", "three", 6u, 1000, 1200) == 0);
    CHECK(lt_cache_size(cache) == 2u);
    CHECK(lt_cache_get(cache, "a", out, sizeof(out), &len, 1300) == -2);
    CHECK(lt_cache_get(cache, "c", out, sizeof(out), &len, 1300) == 0);
    lt_cache_clear(cache);
    CHECK(lt_cache_size(cache) == 0u);
    lt_cache_free(cache);
    return 0;
}
