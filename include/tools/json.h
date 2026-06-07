#ifndef LT_JSON_H
#define LT_JSON_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API int lt_json_append_escaped(lt_buf_t *buf, const char *text);
LT_API int lt_json_append_string(lt_buf_t *buf, const char *text);
LT_API int lt_json_append_key_string(lt_buf_t *buf, const char *key, const char *value, bool comma);
LT_API int lt_json_append_key_int(lt_buf_t *buf, const char *key, int64_t value, bool comma);
LT_API int lt_json_append_key_bool(lt_buf_t *buf, const char *key, bool value, bool comma);

LT_API int lt_json_get_string(const char *json, const char *key, char *out, size_t out_size);
LT_API int lt_json_get_int64(const char *json, const char *key, int64_t *out_value);
LT_API int lt_json_get_bool(const char *json, const char *key, bool *out_value);

#ifdef __cplusplus
}
#endif

#endif
