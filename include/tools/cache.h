#ifndef LT_CACHE_H
#define LT_CACHE_H

#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_cache lt_cache_t;

LT_API int lt_cache_new(size_t max_entries, lt_cache_t **out_cache);
LT_API void lt_cache_free(lt_cache_t *cache);
LT_API void lt_cache_clear(lt_cache_t *cache);
LT_API int lt_cache_put(lt_cache_t *cache, const char *key, const void *value, size_t value_len,
                        int64_t ttl_ms, int64_t now_ms);
LT_API int lt_cache_get(lt_cache_t *cache, const char *key, void *out_value, size_t out_size,
                        size_t *out_len, int64_t now_ms);
LT_API size_t lt_cache_expire(lt_cache_t *cache, int64_t now_ms);
LT_API size_t lt_cache_size(const lt_cache_t *cache);

#ifdef __cplusplus
}
#endif

#endif
