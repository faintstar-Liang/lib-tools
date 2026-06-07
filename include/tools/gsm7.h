#ifndef LT_GSM7_H
#define LT_GSM7_H

#include <stdbool.h>
#include <stddef.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API size_t lt_gsm7_packed_size(size_t septet_count, size_t bit_offset);
LT_API int lt_gsm7_text_to_septets(const char *text, unsigned char *out,
                                   size_t out_size, size_t *out_septets);
LT_API int lt_gsm7_septets_to_text(const unsigned char *septets, size_t septet_count,
                                   lt_buf_t *out);
LT_API int lt_gsm7_pack(const unsigned char *septets, size_t septet_count, size_t bit_offset,
                        unsigned char *out, size_t out_size, size_t *out_len);
LT_API int lt_gsm7_unpack(const unsigned char *packed, size_t packed_len, size_t septet_count,
                          size_t bit_offset, unsigned char *out, size_t out_size);
LT_API int lt_gsm7_can_encode(const char *text, size_t *out_septets);

#ifdef __cplusplus
}
#endif

#endif
