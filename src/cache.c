#include <tools/cache.h>

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef struct lt_cache_entry {
    bool used;
    char *key;
    unsigned char *value;
    size_t value_len;
    int64_t expires_ms;
    uint64_t tick;
} lt_cache_entry_t;

struct lt_cache {
    lt_cache_entry_t *entries;
    size_t max_entries;
    size_t count;
    uint64_t clock;
};

static void lt_cache_entry_clear(lt_cache_entry_t *entry)
{
    if (entry != NULL) {
        free(entry->key);
        free(entry->value);
        memset(entry, 0, sizeof(*entry));
    }
}

int lt_cache_new(size_t max_entries, lt_cache_t **out_cache)
{
    lt_cache_t *cache;

    if (out_cache == NULL || max_entries == 0u) {
        return -EINVAL;
    }
    cache = (lt_cache_t *)calloc(1u, sizeof(*cache));
    if (cache == NULL) {
        return -ENOMEM;
    }
    cache->entries = (lt_cache_entry_t *)calloc(max_entries, sizeof(cache->entries[0]));
    if (cache->entries == NULL) {
        free(cache);
        return -ENOMEM;
    }
    cache->max_entries = max_entries;
    *out_cache = cache;
    return 0;
}

void lt_cache_free(lt_cache_t *cache)
{
    if (cache != NULL) {
        lt_cache_clear(cache);
        free(cache->entries);
        free(cache);
    }
}

void lt_cache_clear(lt_cache_t *cache)
{
    size_t i;

    if (cache == NULL) {
        return;
    }
    for (i = 0u; i < cache->max_entries; i++) {
        lt_cache_entry_clear(&cache->entries[i]);
    }
    cache->count = 0u;
}

static lt_cache_entry_t *lt_cache_find(lt_cache_t *cache, const char *key)
{
    size_t i;

    for (i = 0u; i < cache->max_entries; i++) {
        if (cache->entries[i].used && strcmp(cache->entries[i].key, key) == 0) {
            return &cache->entries[i];
        }
    }
    return NULL;
}

static lt_cache_entry_t *lt_cache_slot(lt_cache_t *cache, int64_t now_ms)
{
    lt_cache_entry_t *oldest = NULL;
    size_t i;

    for (i = 0u; i < cache->max_entries; i++) {
        lt_cache_entry_t *entry = &cache->entries[i];
        if (!entry->used) {
            return entry;
        }
        if (entry->expires_ms <= now_ms) {
            lt_cache_entry_clear(entry);
            cache->count--;
            return entry;
        }
        if (oldest == NULL || entry->tick < oldest->tick) {
            oldest = entry;
        }
    }
    lt_cache_entry_clear(oldest);
    cache->count--;
    return oldest;
}

int lt_cache_put(lt_cache_t *cache, const char *key, const void *value, size_t value_len,
                 int64_t ttl_ms, int64_t now_ms)
{
    lt_cache_entry_t *entry;
    char *key_copy;
    unsigned char *value_copy;

    if (cache == NULL || key == NULL || value == NULL || value_len == 0u || ttl_ms <= 0) {
        return -EINVAL;
    }
    key_copy = strdup(key);
    if (key_copy == NULL) {
        return -ENOMEM;
    }
    value_copy = (unsigned char *)malloc(value_len);
    if (value_copy == NULL) {
        free(key_copy);
        return -ENOMEM;
    }
    memcpy(value_copy, value, value_len);
    entry = lt_cache_find(cache, key);
    if (entry == NULL) {
        entry = lt_cache_slot(cache, now_ms);
    } else {
        free(entry->key);
        free(entry->value);
    }
    entry->key = key_copy;
    entry->value = value_copy;
    entry->value_len = value_len;
    entry->expires_ms = now_ms + ttl_ms;
    entry->tick = ++cache->clock;
    if (!entry->used) {
        entry->used = true;
        cache->count++;
    }
    return 0;
}

int lt_cache_get(lt_cache_t *cache, const char *key, void *out_value, size_t out_size,
                 size_t *out_len, int64_t now_ms)
{
    lt_cache_entry_t *entry;

    if (cache == NULL || key == NULL || out_value == NULL) {
        return -EINVAL;
    }
    entry = lt_cache_find(cache, key);
    if (entry == NULL) {
        return -ENOENT;
    }
    if (entry->expires_ms <= now_ms) {
        lt_cache_entry_clear(entry);
        cache->count--;
        return -ENOENT;
    }
    if (entry->value_len > out_size) {
        return -ENOSPC;
    }
    memcpy(out_value, entry->value, entry->value_len);
    if (out_len != NULL) {
        *out_len = entry->value_len;
    }
    entry->tick = ++cache->clock;
    return 0;
}

size_t lt_cache_expire(lt_cache_t *cache, int64_t now_ms)
{
    size_t expired = 0u;
    size_t i;

    if (cache == NULL) {
        return 0u;
    }
    for (i = 0u; i < cache->max_entries; i++) {
        if (cache->entries[i].used && cache->entries[i].expires_ms <= now_ms) {
            lt_cache_entry_clear(&cache->entries[i]);
            cache->count--;
            expired++;
        }
    }
    return expired;
}

size_t lt_cache_size(const lt_cache_t *cache)
{
    return cache == NULL ? 0u : cache->count;
}
