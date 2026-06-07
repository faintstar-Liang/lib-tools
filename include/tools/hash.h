#ifndef LT_HASH_H
#define LT_HASH_H

#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_SHA256_DIGEST_LEN 32
#define LT_SHA256_HEX_LEN 65

typedef struct lt_sha256 {
    uint32_t state[8];
    uint64_t bit_len;
    unsigned char buffer[64];
    size_t buffer_len;
} lt_sha256_t;

LT_API void lt_sha256_init(lt_sha256_t *sha);
LT_API void lt_sha256_update(lt_sha256_t *sha, const void *data, size_t len);
LT_API void lt_sha256_final(lt_sha256_t *sha, unsigned char digest[LT_SHA256_DIGEST_LEN]);
LT_API int lt_sha256_hex(const void *data, size_t len, char out_hex[LT_SHA256_HEX_LEN]);
LT_API int lt_sha256_file(const char *path, char out_hex[LT_SHA256_HEX_LEN]);

#ifdef __cplusplus
}
#endif

#endif
