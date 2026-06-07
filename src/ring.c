#include <tools/ring.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct lt_ring {
    unsigned char *data;
    size_t capacity;
    size_t start;
    size_t size;
    uint64_t total_written;
};

int lt_ring_new(size_t capacity, lt_ring_t **out_ring)
{
    lt_ring_t *ring;

    if (capacity == 0u || out_ring == NULL) {
        return -EINVAL;
    }

    ring = (lt_ring_t *)calloc(1u, sizeof(*ring));
    if (ring == NULL) {
        return -ENOMEM;
    }
    ring->data = (unsigned char *)malloc(capacity);
    if (ring->data == NULL) {
        free(ring);
        return -ENOMEM;
    }
    ring->capacity = capacity;
    *out_ring = ring;
    return 0;
}

void lt_ring_free(lt_ring_t *ring)
{
    if (ring == NULL) {
        return;
    }
    free(ring->data);
    free(ring);
}

size_t lt_ring_capacity(const lt_ring_t *ring)
{
    return ring == NULL ? 0u : ring->capacity;
}

size_t lt_ring_size(const lt_ring_t *ring)
{
    return ring == NULL ? 0u : ring->size;
}

uint64_t lt_ring_total_written(const lt_ring_t *ring)
{
    return ring == NULL ? 0u : ring->total_written;
}

void lt_ring_clear(lt_ring_t *ring)
{
    if (ring == NULL) {
        return;
    }
    ring->start = 0u;
    ring->size = 0u;
}

static size_t lt_ring_index(const lt_ring_t *ring, size_t offset)
{
    return (ring->start + offset) % ring->capacity;
}

int lt_ring_write(lt_ring_t *ring, const void *data, size_t len)
{
    const unsigned char *bytes = (const unsigned char *)data;
    size_t original_len = len;
    size_t offset;

    if (ring == NULL || (bytes == NULL && len > 0u)) {
        return -EINVAL;
    }
    if (len == 0u) {
        return 0;
    }

    if (len >= ring->capacity) {
        bytes += len - ring->capacity;
        len = ring->capacity;
        memcpy(ring->data, bytes, len);
        ring->start = 0u;
        ring->size = len;
        ring->total_written += original_len;
        return 0;
    }

    if (ring->size + len > ring->capacity) {
        size_t drop = ring->size + len - ring->capacity;
        ring->start = lt_ring_index(ring, drop);
        ring->size -= drop;
    }

    offset = lt_ring_index(ring, ring->size);
    if (offset + len <= ring->capacity) {
        memcpy(ring->data + offset, bytes, len);
    } else {
        size_t first = ring->capacity - offset;
        memcpy(ring->data + offset, bytes, first);
        memcpy(ring->data, bytes + first, len - first);
    }
    ring->size += len;
    ring->total_written += original_len;
    return 0;
}

int lt_ring_copy(const lt_ring_t *ring, void *out, size_t out_size, size_t *out_len)
{
    unsigned char *dst = (unsigned char *)out;

    if (ring == NULL || (dst == NULL && ring->size > 0u)) {
        return -EINVAL;
    }
    if (out_size < ring->size) {
        return -ENOSPC;
    }
    if (ring->size > 0u) {
        if (ring->start + ring->size <= ring->capacity) {
            memcpy(dst, ring->data + ring->start, ring->size);
        } else {
            size_t first = ring->capacity - ring->start;
            memcpy(dst, ring->data + ring->start, first);
            memcpy(dst + first, ring->data, ring->size - first);
        }
    }
    if (out_len != NULL) {
        *out_len = ring->size;
    }
    return 0;
}

int lt_ring_snapshot(const lt_ring_t *ring, lt_buf_t *out)
{
    size_t old_size;
    int rc;

    if (ring == NULL || out == NULL) {
        return -EINVAL;
    }
    old_size = lt_buf_size(out);
    rc = lt_buf_reserve(out, old_size + ring->size + 1u);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append(out, "", 0u);
    if (rc != 0) {
        return rc;
    }
    if (ring->size == 0u) {
        return 0;
    }
    if (ring->start + ring->size <= ring->capacity) {
        return lt_buf_append(out, ring->data + ring->start, ring->size);
    }
    {
        size_t first = ring->capacity - ring->start;
        rc = lt_buf_append(out, ring->data + ring->start, first);
        return rc != 0 ? rc : lt_buf_append(out, ring->data, ring->size - first);
    }
}

int lt_ring_find(const lt_ring_t *ring, const void *needle, size_t needle_len, size_t *out_offset)
{
    const unsigned char *n = (const unsigned char *)needle;
    size_t i;

    if (ring == NULL || n == NULL || needle_len == 0u) {
        return -EINVAL;
    }
    if (needle_len > ring->size) {
        return -ENOENT;
    }
    for (i = 0u; i + needle_len <= ring->size; i++) {
        size_t j;
        for (j = 0u; j < needle_len; j++) {
            if (ring->data[lt_ring_index(ring, i + j)] != n[j]) {
                break;
            }
        }
        if (j == needle_len) {
            if (out_offset != NULL) {
                *out_offset = i;
            }
            return 0;
        }
    }
    return -ENOENT;
}
