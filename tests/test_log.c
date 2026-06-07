#include <tools/log.h>

#include <stdbool.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

typedef struct log_capture {
    bool called;
    lt_log_level_t level;
    char message[256];
} log_capture_t;

static void capture_sink(lt_log_level_t level, const char *message, void *user_data)
{
    log_capture_t *capture = (log_capture_t *)user_data;

    capture->called = true;
    capture->level = level;
    strncpy(capture->message, message, sizeof(capture->message) - 1u);
    capture->message[sizeof(capture->message) - 1u] = '\0';
}

int main(void)
{
    log_capture_t capture = {0};

    CHECK(strcmp(lt_log_level_name(LT_LOG_INFO), "INFO") == 0);
    CHECK(lt_log_set_level(LT_LOG_WARN) == 0);
    CHECK(lt_log_set_level((lt_log_level_t)99) == -22);
    CHECK(lt_log_set_sink(capture_sink, &capture) == 0);

    lt_log_info("hidden message");
    CHECK(!capture.called);

    lt_log_warn("visible %d", 7);
    CHECK(capture.called);
    CHECK(capture.level == LT_LOG_WARN);
    CHECK(strstr(capture.message, "WARN: visible 7") != NULL);

    lt_log_reset_sink();
    CHECK(lt_log_set_level(LT_LOG_INFO) == 0);
    return 0;
}
