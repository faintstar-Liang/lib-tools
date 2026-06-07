#ifndef LT_CONFIG_H
#define LT_CONFIG_H

#include <stdbool.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lt_config lt_config_t;

LT_API int lt_config_new(lt_config_t **out_config);
LT_API int lt_config_load(const char *path, lt_config_t **out_config);
LT_API void lt_config_free(lt_config_t *config);
LT_API int lt_config_set_string(lt_config_t *config, const char *section, const char *key, const char *value);
LT_API int lt_config_get_string(const lt_config_t *config, const char *section, const char *key, const char **out_value);
LT_API int lt_config_get_int(const lt_config_t *config, const char *section, const char *key, int *out_value);
LT_API int lt_config_get_bool(const lt_config_t *config, const char *section, const char *key, bool *out_value);

#ifdef __cplusplus
}
#endif

#endif
