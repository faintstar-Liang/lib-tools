#ifndef LT_UTF_H
#define LT_UTF_H

#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum lt_utf_mode {
    LT_UTF_STRICT = 0,
    LT_UTF_REPLACE = 1
} lt_utf_mode_t;

LT_API int lt_utf8_next(const char **cursor, uint32_t *out_codepoint);
LT_API int lt_utf8_append_codepoint(lt_buf_t *out, uint32_t codepoint);
LT_API int lt_utf8_to_utf16be(const char *text, lt_utf_mode_t mode,
                              unsigned char *out, size_t out_size, size_t *out_len,
                              size_t *out_units);
LT_API int lt_utf16be_to_utf8(const unsigned char *data, size_t len, lt_utf_mode_t mode,
                              lt_buf_t *out, size_t *out_units);
LT_API int lt_utf8_count_utf16_units(const char *text, lt_utf_mode_t mode, size_t *out_units);

#ifdef __cplusplus
}
#endif

#endif
