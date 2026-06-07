#ifndef LT_RING_H
#define LT_RING_H

#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_ring lt_ring_t;

LT_API int lt_ring_new(size_t capacity, lt_ring_t **out_ring);
LT_API void lt_ring_free(lt_ring_t *ring);
LT_API size_t lt_ring_capacity(const lt_ring_t *ring);
LT_API size_t lt_ring_size(const lt_ring_t *ring);
LT_API uint64_t lt_ring_total_written(const lt_ring_t *ring);
LT_API void lt_ring_clear(lt_ring_t *ring);
LT_API int lt_ring_write(lt_ring_t *ring, const void *data, size_t len);
LT_API int lt_ring_copy(const lt_ring_t *ring, void *out, size_t out_size, size_t *out_len);
LT_API int lt_ring_snapshot(const lt_ring_t *ring, lt_buf_t *out);
LT_API int lt_ring_find(const lt_ring_t *ring, const void *needle, size_t needle_len, size_t *out_offset);

#ifdef __cplusplus
}
#endif

#endif
