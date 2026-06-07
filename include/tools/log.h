#ifndef LT_LOG_H
#define LT_LOG_H

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum lt_log_level {
    LT_LOG_TRACE = 0,
    LT_LOG_DEBUG = 1,
    LT_LOG_INFO = 2,
    LT_LOG_WARN = 3,
    LT_LOG_ERROR = 4,
    LT_LOG_FATAL = 5,
    LT_LOG_OFF = 6
} lt_log_level_t;

typedef void (*lt_log_sink_fn)(lt_log_level_t level, const char *message, void *user_data);

LT_API const char *lt_log_level_name(lt_log_level_t level);
LT_API lt_log_level_t lt_log_get_level(void);
LT_API int lt_log_set_level(lt_log_level_t level);
LT_API int lt_log_set_sink(lt_log_sink_fn sink, void *user_data);
LT_API void lt_log_reset_sink(void);
LT_API void lt_log_write(lt_log_level_t level, const char *fmt, ...) LT_PRINTF(2, 3);

#define lt_log_trace(...) lt_log_write(LT_LOG_TRACE, __VA_ARGS__)
#define lt_log_debug(...) lt_log_write(LT_LOG_DEBUG, __VA_ARGS__)
#define lt_log_info(...) lt_log_write(LT_LOG_INFO, __VA_ARGS__)
#define lt_log_warn(...) lt_log_write(LT_LOG_WARN, __VA_ARGS__)
#define lt_log_error(...) lt_log_write(LT_LOG_ERROR, __VA_ARGS__)
#define lt_log_fatal(...) lt_log_write(LT_LOG_FATAL, __VA_ARGS__)

#ifdef __cplusplus
}
#endif

#endif
