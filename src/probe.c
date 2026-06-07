#include <tools/probe.h>

#include <tools/json.h>
#include <tools/random.h>
#include <tools/time.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static void lt_probe_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
}

int lt_probe_result_init(lt_probe_result_t *result, const char *type, const char *target)
{
    int rc;

    if (result == NULL || type == NULL || target == NULL) {
        return -EINVAL;
    }
    memset(result, 0, sizeof(*result));
    rc = lt_random_hex(result->id, sizeof(result->id), 8u);
    if (rc != 0) {
        (void)snprintf(result->id, sizeof(result->id), "p%lld", (long long)lt_time_monotonic_ms());
    }
    lt_probe_copy(result->type, sizeof(result->type), type);
    lt_probe_copy(result->target, sizeof(result->target), target);
    lt_probe_copy(result->status, sizeof(result->status), "running");
    lt_probe_copy(result->capability_status, sizeof(result->capability_status), "ok");
    lt_probe_copy(result->result_json, sizeof(result->result_json), "{}");
    result->started_ms = lt_time_wall_ms();
    return 0;
}

int lt_probe_result_set_json(lt_probe_result_t *result, const char *json)
{
    if (result == NULL || json == NULL) {
        return -EINVAL;
    }
    if (strlen(json) >= sizeof(result->result_json)) {
        return -ENOSPC;
    }
    strcpy(result->result_json, json);
    return 0;
}

int lt_probe_result_finish(lt_probe_result_t *result, const char *status,
                           int error_code, const char *error_message)
{
    if (result == NULL) {
        return -EINVAL;
    }
    lt_probe_copy(result->status, sizeof(result->status), status == NULL ? "done" : status);
    result->error_code = error_code;
    lt_probe_copy(result->error_message, sizeof(result->error_message), error_message);
    result->finished_ms = lt_time_wall_ms();
    return 0;
}

void lt_probe_history_init(lt_probe_history_t *history)
{
    if (history != NULL) {
        memset(history, 0, sizeof(*history));
    }
}

int lt_probe_history_add(lt_probe_history_t *history, const lt_probe_result_t *result)
{
    if (history == NULL || result == NULL) {
        return -EINVAL;
    }
    history->items[history->next] = *result;
    history->next = (history->next + 1u) % LT_PROBE_HISTORY_MAX;
    if (history->count < LT_PROBE_HISTORY_MAX) {
        history->count++;
    }
    history->sequence++;
    return 0;
}

const lt_probe_result_t *lt_probe_history_find(const lt_probe_history_t *history, const char *id)
{
    size_t i;

    if (history == NULL || id == NULL) {
        return NULL;
    }
    for (i = 0u; i < history->count; i++) {
        if (strcmp(history->items[i].id, id) == 0) {
            return &history->items[i];
        }
    }
    return NULL;
}

int lt_probe_result_json(const lt_probe_result_t *result, lt_buf_t *out)
{
    int rc;

    if (result == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", result->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "type", result->type, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "target", result->target, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "started_ms", result->started_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "finished_ms", result->finished_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "status", result->status, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "error_code", result->error_code, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "error_message", result->error_message, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "capability_status", result->capability_status, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"result\":");
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, result->result_json[0] == '\0' ? "{}" : result->result_json);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int lt_probe_history_json(const lt_probe_history_t *history, lt_buf_t *out)
{
    size_t n;
    bool comma = false;
    int rc;

    if (history == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"probes\":[");
    for (n = 0u; rc == 0 && n < history->count; n++) {
        size_t idx = (history->next + LT_PROBE_HISTORY_MAX - history->count + n) % LT_PROBE_HISTORY_MAX;
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_probe_result_json(&history->items[idx], out);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}
