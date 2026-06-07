#ifndef LT_BUF_H
#define LT_BUF_H

#include <stddef.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_buf lt_buf_t;

LT_API int lt_buf_new(size_t initial_capacity, lt_buf_t **out_buf);
LT_API void lt_buf_free(lt_buf_t *buf);
LT_API const char *lt_buf_data(const lt_buf_t *buf);
LT_API char *lt_buf_mutable_data(lt_buf_t *buf);
LT_API size_t lt_buf_size(const lt_buf_t *buf);
LT_API size_t lt_buf_capacity(const lt_buf_t *buf);
LT_API void lt_buf_clear(lt_buf_t *buf);
LT_API int lt_buf_reserve(lt_buf_t *buf, size_t capacity);
LT_API int lt_buf_append(lt_buf_t *buf, const void *data, size_t len);
LT_API int lt_buf_append_cstr(lt_buf_t *buf, const char *text);
LT_API int lt_buf_appendf(lt_buf_t *buf, const char *fmt, ...) LT_PRINTF(2, 3);
LT_API int lt_buf_consume(lt_buf_t *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif
