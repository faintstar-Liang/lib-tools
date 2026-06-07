#ifndef LT_RANDOM_H
#define LT_RANDOM_H

#include <stddef.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API int lt_random_bytes(void *out, size_t len);
LT_API int lt_random_hex(char *out, size_t out_size, size_t byte_len);

#ifdef __cplusplus
}
#endif

#endif
