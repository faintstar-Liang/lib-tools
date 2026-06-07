#include <tools/log.h>

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lt_log_level_t g_level = LT_LOG_INFO;
static lt_log_sink_fn g_sink = NULL;
static void *g_sink_data = NULL;

static void lt_log_default_sink(lt_log_level_t level, const char *message, void *user_data)
{
    (void)level;
    (void)user_data;
    fprintf(stderr, "%s\n", message);
}

const char *lt_log_level_name(lt_log_level_t level)
{
    switch (level) {
    case LT_LOG_TRACE:
        return "TRACE";
    case LT_LOG_DEBUG:
        return "DEBUG";
    case LT_LOG_INFO:
        return "INFO";
    case LT_LOG_WARN:
        return "WARN";
    case LT_LOG_ERROR:
        return "ERROR";
    case LT_LOG_FATAL:
        return "FATAL";
    case LT_LOG_OFF:
        return "OFF";
    default:
        return "UNKNOWN";
    }
}

lt_log_level_t lt_log_get_level(void)
{
    return g_level;
}

int lt_log_set_level(lt_log_level_t level)
{
    if (level < LT_LOG_TRACE || level > LT_LOG_OFF) {
        return -EINVAL;
    }

    g_level = level;
    return 0;
}

int lt_log_set_sink(lt_log_sink_fn sink, void *user_data)
{
    if (sink == NULL) {
        return -EINVAL;
    }

    g_sink = sink;
    g_sink_data = user_data;
    return 0;
}

void lt_log_reset_sink(void)
{
    g_sink = NULL;
    g_sink_data = NULL;
}

void lt_log_write(lt_log_level_t level, const char *fmt, ...)
{
    char stack_message[1024];
    char *formatted = stack_message;
    char *with_level = NULL;
    int needed;
    int prefixed_needed;
    va_list args;
    va_list copy;
    lt_log_sink_fn sink;

    if (fmt == NULL || level < g_level || g_level == LT_LOG_OFF || level == LT_LOG_OFF) {
        return;
    }

    va_start(args, fmt);
    va_copy(copy, args);
    needed = vsnprintf(stack_message, sizeof(stack_message), fmt, args);
    va_end(args);

    if (needed < 0) {
        va_end(copy);
        return;
    }

    if ((size_t)needed >= sizeof(stack_message)) {
        formatted = (char *)malloc((size_t)needed + 1u);
        if (formatted == NULL) {
            va_end(copy);
            return;
        }
        (void)vsnprintf(formatted, (size_t)needed + 1u, fmt, copy);
    }
    va_end(copy);

    prefixed_needed = snprintf(NULL, 0, "%s: %s", lt_log_level_name(level), formatted);
    if (prefixed_needed >= 0) {
        with_level = (char *)malloc((size_t)prefixed_needed + 1u);
    }

    if (with_level != NULL) {
        (void)snprintf(with_level, (size_t)prefixed_needed + 1u, "%s: %s", lt_log_level_name(level), formatted);
        sink = g_sink != NULL ? g_sink : lt_log_default_sink;
        sink(level, with_level, g_sink_data);
        free(with_level);
    }

    if (formatted != stack_message) {
        free(formatted);
    }
}
