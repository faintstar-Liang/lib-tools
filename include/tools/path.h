#ifndef LT_PATH_H
#define LT_PATH_H

#include <stdbool.h>
#include <stddef.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API bool lt_path_is_safe_relative(const char *path);
LT_API int lt_path_normalize_relative(const char *path, char *out, size_t out_size);
LT_API int lt_path_join_under_root(const char *root, const char *relative, char *out, size_t out_size);
LT_API const char *lt_path_mime_type(const char *path);
LT_API bool lt_path_has_audio_extension(const char *path);

#ifdef __cplusplus
}
#endif

#endif
