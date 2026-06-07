#ifndef LT_BASE64_H
#define LT_BASE64_H

#include <stddef.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API size_t lt_base64_encoded_size(size_t len);
LT_API size_t lt_base64_decoded_max_size(const char *text);
LT_API int lt_base64_encode(const void *input, size_t len, char *out, size_t out_size);
LT_API int lt_base64_decode(const char *text, void *out, size_t out_size, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif
