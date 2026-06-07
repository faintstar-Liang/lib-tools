#ifndef LT_HEX_H
#define LT_HEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API int lt_hex_encode(const void *data, size_t len, bool uppercase, char *out, size_t out_size);
LT_API int lt_hex_decode(const char *text, void *out, size_t out_size, size_t *out_len);
LT_API int lt_hex_dump_line(const void *data, size_t len, uint64_t offset, char *out, size_t out_size);
LT_API int lt_hex_printable(const void *data, size_t len, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif
