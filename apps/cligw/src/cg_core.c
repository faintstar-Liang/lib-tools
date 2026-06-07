#include "cg_core.h"

#include <tools/base64.h>
#include <tools/error.h>
#include <tools/json.h>
#include <tools/time.h>

#include <errno.h>
#include <fcntl.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned long g_cg_token_counter = 1u;

static void cg_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    (void)snprintf(dst, dst_size, "%s", src);
}

void cg_make_token(char out[CG_TOKEN_LEN])
{
    unsigned char bytes[16];
    ssize_t n = -1;
    int fd;
    size_t i;
    static const char hex[] = "0123456789abcdef";

    if (out == NULL) {
        return;
    }
    fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        n = read(fd, bytes, sizeof(bytes));
        close(fd);
    }
    if (n != (ssize_t)sizeof(bytes)) {
        uint64_t seed = (uint64_t)lt_time_wall_ms() ^ ((uint64_t)getpid() << 15u) ^ g_cg_token_counter++;
        for (i = 0u; i < sizeof(bytes); i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            bytes[i] = (unsigned char)(seed >> 32u);
        }
    }
    for (i = 0u; i < sizeof(bytes); i++) {
        out[i * 2u] = hex[(bytes[i] >> 4u) & 0x0fu];
        out[i * 2u + 1u] = hex[bytes[i] & 0x0fu];
    }
    out[CG_TOKEN_LEN - 1u] = '\0';
}

int cg_manager_set_token(cg_manager_t *manager, const char *token_option)
{
    if (manager == NULL) {
        return -EINVAL;
    }
    manager->token[0] = '\0';
    manager->token_enabled = false;
    if (token_option == NULL || token_option[0] == '\0' || strcmp(token_option, "off") == 0) {
        return 0;
    }
    manager->token_enabled = true;
    if (strcmp(token_option, "auto") == 0) {
        cg_make_token(manager->token);
    } else {
        cg_copy(manager->token, sizeof(manager->token), token_option);
    }
    return manager->token[0] == '\0' ? -EINVAL : 0;
}

void cg_manager_init(cg_manager_t *manager, const char *token_option)
{
    if (manager == NULL) {
        return;
    }
    memset(manager, 0, sizeof(*manager));
    manager->next_session = 1u;
    (void)cg_manager_set_token(manager, token_option);
}

static void cg_session_free_runtime(cg_session_t *session)
{
    if (session == NULL) {
        return;
    }
    if (session->upstream_watch != NULL) {
        lt_fd_free(session->upstream_watch);
        session->upstream_watch = NULL;
    }
    if (session->upstream_fd >= 0) {
        close(session->upstream_fd);
        session->upstream_fd = -1;
    }
    lt_telnet_free(session->telnet);
    session->telnet = NULL;
    lt_buf_free(session->upstream_out);
    session->upstream_out = NULL;
    lt_ring_free(session->history);
    session->history = NULL;
}

void cg_manager_close(cg_manager_t *manager)
{
    size_t i;

    if (manager == NULL) {
        return;
    }
    for (i = 0u; i < manager->session_count; i++) {
        cg_session_free_runtime(&manager->sessions[i]);
    }
}

bool cg_token_ok(const cg_manager_t *manager, const char *token)
{
    if (manager == NULL) {
        return false;
    }
    if (!manager->token_enabled) {
        return true;
    }
    return token != NULL && strcmp(manager->token, token) == 0;
}

int cg_manager_add_profile(cg_manager_t *manager, const cg_profile_t *profile)
{
    cg_profile_t *slot;

    if (manager == NULL || profile == NULL || profile->name[0] == '\0' ||
        profile->host[0] == '\0' || profile->port == 0u) {
        return -EINVAL;
    }
    if (cg_profile_find(manager, profile->name) != NULL) {
        return -EEXIST;
    }
    if (manager->profile_count >= CG_MAX_PROFILES) {
        return -ENOSPC;
    }
    slot = &manager->profiles[manager->profile_count++];
    *slot = *profile;
    if (slot->prompt_regex[0] == '\0') {
        cg_copy(slot->prompt_regex, sizeof(slot->prompt_regex), "[#>$] *$");
    }
    if (slot->connect_timeout_ms <= 0) {
        slot->connect_timeout_ms = 5000;
    }
    if (slot->idle_timeout_ms < 0) {
        slot->idle_timeout_ms = 0;
    }
    return 0;
}

static int cg_parse_u16(const char *text, uint16_t *out)
{
    char *end = NULL;
    unsigned long value;

    if (text == NULL || out == NULL) {
        return -EINVAL;
    }
    value = strtoul(text, &end, 10);
    if (end == text || *end != '\0' || value == 0u || value > 65535u) {
        return -EINVAL;
    }
    *out = (uint16_t)value;
    return 0;
}

int cg_manager_add_profile_spec(cg_manager_t *manager, const char *spec, const char *prompt_regex)
{
    cg_profile_t profile;
    const char *equals;
    const char *colon;
    size_t name_len;
    size_t host_len;

    if (manager == NULL || spec == NULL) {
        return -EINVAL;
    }
    equals = strchr(spec, '=');
    if (equals == NULL || equals == spec || equals[1] == '\0') {
        return -EINVAL;
    }
    colon = strrchr(equals + 1, ':');
    memset(&profile, 0, sizeof(profile));
    name_len = (size_t)(equals - spec);
    if (name_len >= sizeof(profile.name)) {
        return -ENAMETOOLONG;
    }
    memcpy(profile.name, spec, name_len);
    profile.name[name_len] = '\0';
    if (colon == NULL) {
        host_len = strlen(equals + 1);
        profile.port = 23u;
    } else {
        host_len = (size_t)(colon - equals - 1);
        if (cg_parse_u16(colon + 1, &profile.port) != 0) {
            return -EINVAL;
        }
    }
    if (host_len == 0u || host_len >= sizeof(profile.host)) {
        return -EINVAL;
    }
    memcpy(profile.host, equals + 1, host_len);
    profile.host[host_len] = '\0';
    cg_copy(profile.prompt_regex, sizeof(profile.prompt_regex), prompt_regex);
    profile.connect_timeout_ms = 5000;
    profile.auto_reconnect = true;
    return cg_manager_add_profile(manager, &profile);
}

cg_profile_t *cg_profile_find(cg_manager_t *manager, const char *name)
{
    size_t i;

    if (manager == NULL || name == NULL) {
        return NULL;
    }
    for (i = 0u; i < manager->profile_count; i++) {
        if (strcmp(manager->profiles[i].name, name) == 0) {
            return &manager->profiles[i];
        }
    }
    return NULL;
}

cg_session_t *cg_session_find(cg_manager_t *manager, const char *name_or_id)
{
    size_t i;

    if (manager == NULL || name_or_id == NULL) {
        return NULL;
    }
    for (i = 0u; i < manager->session_count; i++) {
        if (strcmp(manager->sessions[i].name, name_or_id) == 0 ||
            strcmp(manager->sessions[i].id, name_or_id) == 0) {
            return &manager->sessions[i];
        }
    }
    return NULL;
}

int cg_session_create(cg_manager_t *manager, const char *profile_name,
                      const char *session_name, cg_session_t **out_session)
{
    cg_profile_t *profile;
    cg_session_t *session;
    const char *effective_name = session_name;
    int rc;

    if (manager == NULL || profile_name == NULL || out_session == NULL) {
        return -EINVAL;
    }
    *out_session = NULL;
    profile = cg_profile_find(manager, profile_name);
    if (profile == NULL) {
        return -ENOENT;
    }
    if (effective_name == NULL || effective_name[0] == '\0') {
        static char generated[CG_MAX_NAME];
        (void)snprintf(generated, sizeof(generated), "s%04lu", manager->next_session);
        effective_name = generated;
    }
    session = cg_session_find(manager, effective_name);
    if (session != NULL) {
        if (strcmp(session->profile.name, profile_name) != 0) {
            return -EEXIST;
        }
        *out_session = session;
        return 0;
    }
    if (manager->session_count >= CG_MAX_SESSIONS) {
        return -ENOSPC;
    }
    session = &manager->sessions[manager->session_count];
    memset(session, 0, sizeof(*session));
    session->upstream_fd = -1;
    session->profile = *profile;
    (void)snprintf(session->id, sizeof(session->id), "s%04lu", manager->next_session++);
    cg_copy(session->name, sizeof(session->name), effective_name);
    session->state = CG_SESSION_CLOSED;
    session->next_seq = 1u;
    session->created_ms = lt_time_wall_ms();
    session->updated_ms = session->created_ms;
    rc = lt_ring_new(CG_HISTORY_SIZE, &session->history);
    rc = rc != 0 ? rc : lt_telnet_new(&session->telnet);
    rc = rc != 0 ? rc : lt_buf_new(4096u, &session->upstream_out);
    if (rc != 0) {
        cg_session_free_runtime(session);
        return rc;
    }
    manager->session_count++;
    *out_session = session;
    return 0;
}

void cg_session_set_state(cg_session_t *session, cg_session_state_t state, const char *message)
{
    if (session == NULL) {
        return;
    }
    session->state = state;
    session->updated_ms = lt_time_wall_ms();
    cg_copy(session->error, sizeof(session->error), state == CG_SESSION_ERROR ? message : "");
}

void cg_session_runtime_close(cg_session_t *session, cg_session_state_t state, const char *reason)
{
    if (session == NULL) {
        return;
    }
    if (session->upstream_watch != NULL) {
        lt_fd_free(session->upstream_watch);
        session->upstream_watch = NULL;
    }
    if (session->upstream_fd >= 0) {
        close(session->upstream_fd);
        session->upstream_fd = -1;
    }
    if (session->telnet != NULL) {
        lt_telnet_reset(session->telnet);
    }
    if (session->upstream_out != NULL) {
        lt_buf_clear(session->upstream_out);
    }
    cg_session_set_state(session, state, reason);
}

int cg_session_append_output(cg_session_t *session, const void *data, size_t len, uint64_t *out_seq)
{
    uint64_t seq;
    int rc;

    if (session == NULL || (data == NULL && len > 0u) || session->history == NULL) {
        return -EINVAL;
    }
    seq = session->next_seq++;
    rc = lt_ring_write(session->history, data, len);
    if (rc != 0) {
        return rc;
    }
    session->updated_ms = lt_time_wall_ms();
    if (out_seq != NULL) {
        *out_seq = seq;
    }
    return 0;
}

uint64_t cg_session_history_mark(const cg_session_t *session)
{
    return session == NULL || session->history == NULL ? 0u : lt_ring_total_written(session->history);
}

static int cg_copy_match(char *dst, size_t dst_size, const char *src, size_t len, bool *truncated)
{
    size_t copy_len;

    if (dst == NULL || dst_size == 0u || src == NULL) {
        return -EINVAL;
    }
    copy_len = len;
    if (copy_len >= dst_size) {
        copy_len = dst_size - 1u;
        if (truncated != NULL) {
            *truncated = true;
        }
    }
    memcpy(dst, src, copy_len);
    dst[copy_len] = '\0';
    return 0;
}

int cg_session_expect_regex(const cg_session_t *session, const char *pattern,
                            uint64_t since_mark, cg_expect_result_t *out_result)
{
    lt_buf_t *snapshot = NULL;
    regex_t regex;
    regmatch_t match;
    const char *text;
    size_t text_len;
    uint64_t start_mark;
    size_t offset = 0u;
    int rc;

    if (session == NULL || pattern == NULL || pattern[0] == '\0' || out_result == NULL) {
        return -EINVAL;
    }
    memset(out_result, 0, sizeof(*out_result));
    rc = lt_buf_new(4096u, &snapshot);
    if (rc != 0) {
        return rc;
    }
    rc = lt_ring_snapshot(session->history, snapshot);
    if (rc != 0) {
        lt_buf_free(snapshot);
        return rc;
    }
    text = lt_buf_data(snapshot);
    text_len = lt_buf_size(snapshot);
    start_mark = lt_ring_total_written(session->history) - text_len;
    if (since_mark > start_mark) {
        uint64_t delta = since_mark - start_mark;
        offset = delta > (uint64_t)text_len ? text_len : (size_t)delta;
    }
    rc = regcomp(&regex, pattern, REG_EXTENDED | REG_NEWLINE);
    if (rc != 0) {
        lt_buf_free(snapshot);
        return -EINVAL;
    }
    rc = regexec(&regex, text + offset, 1u, &match, 0);
    if (rc == REG_NOMATCH) {
        regfree(&regex);
        lt_buf_free(snapshot);
        return -ENOENT;
    }
    if (rc != 0 || match.rm_so < 0 || match.rm_eo < match.rm_so) {
        regfree(&regex);
        lt_buf_free(snapshot);
        return -EINVAL;
    }
    out_result->matched = true;
    (void)cg_copy_match(out_result->before, sizeof(out_result->before),
                        text + offset, (size_t)match.rm_so, &out_result->truncated);
    (void)cg_copy_match(out_result->match, sizeof(out_result->match),
                        text + offset + match.rm_so,
                        (size_t)(match.rm_eo - match.rm_so), &out_result->truncated);
    regfree(&regex);
    lt_buf_free(snapshot);
    return 0;
}

const char *cg_session_state_name(cg_session_state_t state)
{
    switch (state) {
    case CG_SESSION_CLOSED:
        return "closed";
    case CG_SESSION_CONNECTING:
        return "connecting";
    case CG_SESSION_OPEN:
        return "open";
    case CG_SESSION_ERROR:
        return "error";
    default:
        return "unknown";
    }
}

int cg_profile_append_json(const cg_profile_t *profile, lt_buf_t *out)
{
    int rc;

    if (profile == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", profile->name, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "host", profile->host, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "port", profile->port, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "prompt_regex", profile->prompt_regex, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "connect_timeout_ms", profile->connect_timeout_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "idle_timeout_ms", profile->idle_timeout_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "auto_reconnect", profile->auto_reconnect, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int cg_append_history_b64(const cg_session_t *session, lt_buf_t *out)
{
    lt_buf_t *snapshot = NULL;
    char *encoded = NULL;
    size_t encoded_size;
    int rc;

    rc = lt_buf_new(4096u, &snapshot);
    if (rc != 0) {
        return rc;
    }
    rc = lt_ring_snapshot(session->history, snapshot);
    if (rc != 0) {
        lt_buf_free(snapshot);
        return rc;
    }
    encoded_size = lt_base64_encoded_size(lt_buf_size(snapshot)) + 1u;
    encoded = (char *)malloc(encoded_size);
    if (encoded == NULL) {
        lt_buf_free(snapshot);
        return -ENOMEM;
    }
    rc = lt_base64_encode(lt_buf_data(snapshot), lt_buf_size(snapshot), encoded, encoded_size);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "history_b64", encoded, true);
    free(encoded);
    lt_buf_free(snapshot);
    return rc;
}

int cg_session_append_json(const cg_session_t *session, bool include_history, lt_buf_t *out)
{
    int rc;

    if (session == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", session->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", session->name, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "profile", session->profile.name, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", cg_session_state_name(session->state), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "next_seq", (int64_t)session->next_seq, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "history_mark", (int64_t)cg_session_history_mark(session), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "attached_clients", (int64_t)session->attached_clients, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "created_ms", session->created_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "updated_ms", session->updated_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "error", session->error, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"profile_info\":");
    rc = rc != 0 ? rc : cg_profile_append_json(&session->profile, out);
    if (include_history) {
        rc = rc != 0 ? rc : cg_append_history_b64(session, out);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int cg_manager_profiles_json(const cg_manager_t *manager, lt_buf_t *out)
{
    size_t i;
    int rc;

    if (manager == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"profiles\":[");
    for (i = 0u; rc == 0 && i < manager->profile_count; i++) {
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : cg_profile_append_json(&manager->profiles[i], out);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int cg_manager_sessions_json(const cg_manager_t *manager, lt_buf_t *out)
{
    size_t i;
    int rc;

    if (manager == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"sessions\":[");
    for (i = 0u; rc == 0 && i < manager->session_count; i++) {
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : cg_session_append_json(&manager->sessions[i], false, out);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

static int cg_append_data_b64(lt_buf_t *out, const char *key, const void *data, size_t len, bool comma)
{
    char *encoded;
    size_t encoded_size = lt_base64_encoded_size(len) + 1u;
    int rc;

    encoded = (char *)malloc(encoded_size);
    if (encoded == NULL) {
        return -ENOMEM;
    }
    rc = lt_base64_encode(data, len, encoded, encoded_size);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, key, encoded, comma);
    free(encoded);
    return rc;
}

int cg_output_event_json(const cg_session_t *session, const void *data, size_t len,
                         uint64_t seq, lt_buf_t *out)
{
    int rc;

    if (session == NULL || out == NULL || (data == NULL && len > 0u)) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "event", "output", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "session_id", session->id, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "session", session->name, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "seq", (int64_t)seq, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "time_wall_ms", lt_time_wall_ms(), true);
    rc = rc != 0 ? rc : cg_append_data_b64(out, "data_b64", data, len, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int cg_status_event_json(const cg_session_t *session, const char *message, lt_buf_t *out)
{
    int rc;

    if (session == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "event", "status", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "session_id", session->id, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "session", session->name, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", cg_session_state_name(session->state), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "message", message == NULL ? "" : message, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"snapshot\":");
    rc = rc != 0 ? rc : cg_session_append_json(session, false, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}
