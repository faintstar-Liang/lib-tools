#include <tools/ring.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    lt_ring_t *ring = NULL;
    lt_buf_t *snapshot = NULL;
    unsigned char bytes[8];
    size_t len = 0u;
    size_t offset = 0u;

    CHECK(lt_ring_new(5u, &ring) == 0);
    CHECK(lt_ring_capacity(ring) == 5u);
    CHECK(lt_ring_write(ring, "abc", 3u) == 0);
    CHECK(lt_ring_size(ring) == 3u);
    CHECK(lt_ring_copy(ring, bytes, sizeof(bytes), &len) == 0);
    CHECK(len == 3u && memcmp(bytes, "abc", 3u) == 0);
    CHECK(lt_ring_write(ring, "def", 3u) == 0);
    CHECK(lt_ring_size(ring) == 5u);
    CHECK(lt_ring_copy(ring, bytes, sizeof(bytes), &len) == 0);
    CHECK(len == 5u && memcmp(bytes, "bcdef", 5u) == 0);
    CHECK(lt_ring_find(ring, "de", 2u, &offset) == 0 && offset == 2u);
    CHECK(lt_ring_find(ring, "\0", 1u, &offset) == -2);
    CHECK(lt_ring_write(ring, "0123456789", 10u) == 0);
    CHECK(lt_ring_copy(ring, bytes, sizeof(bytes), &len) == 0);
    CHECK(len == 5u && memcmp(bytes, "56789", 5u) == 0);
    CHECK(lt_ring_write(ring, "a\0b", 3u) == 0);
    CHECK(lt_ring_find(ring, "\0b", 2u, &offset) == 0);
    CHECK(lt_buf_new(0u, &snapshot) == 0);
    CHECK(lt_ring_snapshot(ring, snapshot) == 0);
    CHECK(lt_buf_size(snapshot) == lt_ring_size(ring));
    lt_buf_free(snapshot);
    lt_ring_clear(ring);
    CHECK(lt_ring_size(ring) == 0u);
    CHECK(lt_ring_total_written(ring) == 19u);
    lt_ring_free(ring);
    return 0;
}
