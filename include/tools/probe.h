#ifndef LT_PROBE_H
#define LT_PROBE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_PROBE_ID_LEN 32
#define LT_PROBE_TYPE_LEN 32
#define LT_PROBE_TARGET_LEN 256
#define LT_PROBE_STATUS_LEN 32
#define LT_PROBE_ERROR_LEN 256
#define LT_PROBE_HISTORY_MAX 64
#define LT_PROBE_RESULT_JSON_LEN 65536

typedef struct lt_probe_result {
    char id[LT_PROBE_ID_LEN];
    char type[LT_PROBE_TYPE_LEN];
    char target[LT_PROBE_TARGET_LEN];
    char status[LT_PROBE_STATUS_LEN];
    int error_code;
    char error_message[LT_PROBE_ERROR_LEN];
    char capability_status[LT_PROBE_ERROR_LEN];
    int64_t started_ms;
    int64_t finished_ms;
    char result_json[LT_PROBE_RESULT_JSON_LEN];
} lt_probe_result_t;

typedef struct lt_probe_history {
    lt_probe_result_t items[LT_PROBE_HISTORY_MAX];
    size_t count;
    size_t next;
    uint64_t sequence;
} lt_probe_history_t;

LT_API int lt_probe_result_init(lt_probe_result_t *result, const char *type, const char *target);
LT_API int lt_probe_result_set_json(lt_probe_result_t *result, const char *json);
LT_API int lt_probe_result_finish(lt_probe_result_t *result, const char *status,
                                  int error_code, const char *error_message);
LT_API void lt_probe_history_init(lt_probe_history_t *history);
LT_API int lt_probe_history_add(lt_probe_history_t *history, const lt_probe_result_t *result);
LT_API const lt_probe_result_t *lt_probe_history_find(const lt_probe_history_t *history, const char *id);
LT_API int lt_probe_result_json(const lt_probe_result_t *result, lt_buf_t *out);
LT_API int lt_probe_history_json(const lt_probe_history_t *history, lt_buf_t *out);

#ifdef __cplusplus
}
#endif

#endif
