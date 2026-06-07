#ifndef LT_METRICS_H
#define LT_METRICS_H

#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API int lt_metrics_append_help(lt_buf_t *out, const char *name, const char *help);
LT_API int lt_metrics_append_type(lt_buf_t *out, const char *name, const char *type);
LT_API int lt_metrics_append_sample(lt_buf_t *out, const char *name, const char *labels,
                                    double value);
LT_API int lt_metrics_append_counter(lt_buf_t *out, const char *name, const char *labels,
                                     uint64_t value);
LT_API int lt_metrics_escape_label_value(const char *value, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif
