#include "serial_core.h"

#include <tools/base64.h>
#include <tools/crc.h>
#include <tools/hex.h>
#include <tools/json.h>
#include <tools/time.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static unsigned long g_token_counter = 1u;

static void st_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    if (src == NULL) {
        src = "";
    }
    (void)snprintf(dst, dst_size, "%s", src);
}

void st_make_token(char out[ST_TOKEN_LEN])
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
        uint64_t seed = (uint64_t)lt_time_wall_ms() ^ ((uint64_t)getpid() << 16u) ^ g_token_counter++;
        for (i = 0u; i < sizeof(bytes); i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            bytes[i] = (unsigned char)(seed >> 32u);
        }
    }
    for (i = 0u; i < sizeof(bytes); i++) {
        out[i * 2u] = hex[(bytes[i] >> 4u) & 0x0fu];
        out[i * 2u + 1u] = hex[bytes[i] & 0x0fu];
    }
    out[ST_TOKEN_LEN - 1u] = '\0';
}

void st_serial_config_default(lt_serial_config_t *config)
{
    lt_serial_config_default(config);
}

static void st_add_default_allow(st_manager_t *manager)
{
    static const char *defaults[] = {
        "/dev/ttyUSB*",
        "/dev/ttyACM*",
        "/dev/ttyS*",
        "/dev/ttyAMA*",
        "/dev/ttyTHS*",
        "/dev/pts/*"
    };
    size_t i;

    for (i = 0u; i < sizeof(defaults) / sizeof(defaults[0]); i++) {
        st_copy(manager->allow_globs[manager->allow_glob_count++],
                sizeof(manager->allow_globs[0]), defaults[i]);
    }
}

void st_manager_init(st_manager_t *manager)
{
    lt_serial_config_t config;
    lt_serial_rs485_t rs485;

    if (manager == NULL) {
        return;
    }
    memset(manager, 0, sizeof(*manager));
    st_add_default_allow(manager);
    lt_serial_config_default(&config);
    memset(&rs485, 0, sizeof(rs485));
    (void)st_manager_add_profile(manager, "115200 8N1 none", &config, &rs485);
    config.baud = 9600;
    (void)st_manager_add_profile(manager, "9600 8N1 none", &config, &rs485);
    config.baud = 115200;
    config.parity = LT_SERIAL_PARITY_EVEN;
    rs485.enabled = true;
    rs485.rts_on_send = true;
    (void)st_manager_add_profile(manager, "RS485 115200 8E1", &config, &rs485);
    (void)st_manager_add_macro_text(manager, "CRLF", "\r\n");
    (void)st_manager_add_macro_text(manager, "AT", "AT\r\n");
}

void st_manager_close(st_manager_t *manager)
{
    size_t i;

    if (manager == NULL) {
        return;
    }
    for (i = 0u; i < manager->session_count; i++) {
        st_session_close(&manager->sessions[i], "manager close");
    }
}

bool st_path_allowed(const st_manager_t *manager, const char *path)
{
    size_t i;

    if (manager == NULL || path == NULL || path[0] != '/') {
        return false;
    }
    if (strstr(path, "/../") != NULL || strstr(path, "/./") != NULL || strcmp(path, "/..") == 0) {
        return false;
    }
    for (i = 0u; i < manager->allow_glob_count; i++) {
        if (fnmatch(manager->allow_globs[i], path, 0) == 0) {
            return true;
        }
    }
    return false;
}

int st_manager_add_profile(st_manager_t *manager, const char *name, const lt_serial_config_t *config,
                           const lt_serial_rs485_t *rs485)
{
    st_profile_t *profile;

    if (manager == NULL || name == NULL || config == NULL) {
        return -EINVAL;
    }
    if (manager->profile_count >= ST_MAX_PROFILES) {
        return -ENOSPC;
    }
    profile = &manager->profiles[manager->profile_count++];
    memset(profile, 0, sizeof(*profile));
    st_copy(profile->name, sizeof(profile->name), name);
    profile->config = *config;
    if (rs485 != NULL) {
        profile->rs485 = *rs485;
    }
    return 0;
}

int st_manager_delete_profile(st_manager_t *manager, const char *name)
{
    size_t i;

    if (manager == NULL || name == NULL || name[0] == '\0') {
        return -EINVAL;
    }
    for (i = 0u; i < manager->profile_count; i++) {
        if (strcmp(manager->profiles[i].name, name) == 0) {
            if (i + 1u < manager->profile_count) {
                memmove(&manager->profiles[i], &manager->profiles[i + 1u],
                        (manager->profile_count - i - 1u) * sizeof(manager->profiles[i]));
            }
            manager->profile_count--;
            memset(&manager->profiles[manager->profile_count], 0, sizeof(manager->profiles[manager->profile_count]));
            return 0;
        }
    }
    return -ENOENT;
}

int st_manager_add_macro_text(st_manager_t *manager, const char *name, const char *text)
{
    st_macro_t *macro;
    size_t len;

    if (manager == NULL || name == NULL || text == NULL) {
        return -EINVAL;
    }
    len = strlen(text);
    if (len > ST_MAX_RECORD_DATA || manager->macro_count >= ST_MAX_MACROS) {
        return -ENOSPC;
    }
    macro = &manager->macros[manager->macro_count++];
    memset(macro, 0, sizeof(*macro));
    st_copy(macro->name, sizeof(macro->name), name);
    memcpy(macro->data, text, len);
    macro->len = len;
    return 0;
}

int st_manager_add_macro_hex(st_manager_t *manager, const char *name, const char *hex)
{
    st_macro_t *macro;
    size_t len = 0u;
    int rc;

    if (manager == NULL || name == NULL || hex == NULL) {
        return -EINVAL;
    }
    if (manager->macro_count >= ST_MAX_MACROS) {
        return -ENOSPC;
    }
    macro = &manager->macros[manager->macro_count];
    memset(macro, 0, sizeof(*macro));
    rc = lt_hex_decode(hex, macro->data, sizeof(macro->data), &len);
    if (rc != 0) {
        return rc;
    }
    st_copy(macro->name, sizeof(macro->name), name);
    macro->len = len;
    manager->macro_count++;
    return 0;
}

const st_macro_t *st_manager_find_macro(const st_manager_t *manager, const char *name)
{
    size_t i;

    if (manager == NULL || name == NULL) {
        return NULL;
    }
    for (i = 0u; i < manager->macro_count; i++) {
        if (strcmp(manager->macros[i].name, name) == 0) {
            return &manager->macros[i];
        }
    }
    return NULL;
}

int st_session_create(st_manager_t *manager, const char *path, const char *name,
                      const lt_serial_config_t *config, st_session_t **out_session)
{
    st_session_t *session;
    lt_serial_config_t effective;

    if (manager == NULL || path == NULL || out_session == NULL) {
        return -EINVAL;
    }
    if (!st_path_allowed(manager, path)) {
        return -EACCES;
    }
    if (manager->session_count >= ST_MAX_SESSIONS) {
        return -ENOSPC;
    }
    if (config == NULL) {
        lt_serial_config_default(&effective);
    } else {
        effective = *config;
    }
    session = &manager->sessions[manager->session_count];
    memset(session, 0, sizeof(*session));
    (void)snprintf(session->id, sizeof(session->id), "s%04u", (unsigned)manager->session_count + 1u);
    st_copy(session->name, sizeof(session->name), name != NULL && name[0] != '\0' ? name : session->id);
    st_copy(session->path, sizeof(session->path), path);
    st_make_token(session->token);
    session->config = effective;
    session->state = ST_SESSION_CLOSED;
    session->next_seq = 1u;
    manager->session_count++;
    *out_session = session;
    return 0;
}

st_session_t *st_session_find(st_manager_t *manager, const char *id)
{
    size_t i;

    if (manager == NULL || id == NULL) {
        return NULL;
    }
    for (i = 0u; i < manager->session_count; i++) {
        if (strcmp(manager->sessions[i].id, id) == 0) {
            return &manager->sessions[i];
        }
    }
    return NULL;
}

int st_session_open(st_manager_t *manager, st_session_t *session)
{
    int rc;

    if (manager == NULL || session == NULL) {
        return -EINVAL;
    }
    if (!st_path_allowed(manager, session->path)) {
        return -EACCES;
    }
    if (session->serial != NULL) {
        return 0;
    }
    rc = lt_serial_open(session->path, &session->config, &session->serial);
    if (rc != 0) {
        session->state = ST_SESSION_ERROR;
        st_copy(session->error, sizeof(session->error), "open failed");
        return rc;
    }
    if (session->rs485.enabled) {
        (void)lt_serial_set_rs485(session->serial, &session->rs485);
    }
    session->state = ST_SESSION_OPEN;
    session->error[0] = '\0';
    return 0;
}

void st_session_close(st_session_t *session, const char *reason)
{
    if (session == NULL) {
        return;
    }
    if (session->watch != NULL) {
        lt_fd_free(session->watch);
        session->watch = NULL;
    }
    if (session->serial != NULL) {
        lt_serial_free(session->serial);
        session->serial = NULL;
    }
    (void)st_session_capture_stop(session);
    session->state = ST_SESSION_CLOSED;
    st_copy(session->error, sizeof(session->error), reason);
}

const char *st_session_state_name(st_session_state_t state)
{
    switch (state) {
    case ST_SESSION_CLOSED:
        return "closed";
    case ST_SESSION_OPEN:
        return "open";
    case ST_SESSION_ERROR:
        return "error";
    default:
        return "unknown";
    }
}

const char *st_record_direction_name(st_record_direction_t direction)
{
    switch (direction) {
    case ST_RECORD_RX:
        return "rx";
    case ST_RECORD_TX:
        return "tx";
    case ST_RECORD_STATUS:
        return "status";
    default:
        return "unknown";
    }
}

static st_record_t *st_session_next_record(st_session_t *session)
{
    st_record_t *record;
    size_t index;

    if (session->history_count < ST_MAX_HISTORY) {
        index = (session->history_start + session->history_count) % ST_MAX_HISTORY;
        session->history_count++;
    } else {
        index = session->history_start;
        session->history_start = (session->history_start + 1u) % ST_MAX_HISTORY;
    }
    record = &session->history[index];
    memset(record, 0, sizeof(*record));
    return record;
}

int st_decode_frame(const void *data, size_t len, char *out, size_t out_size)
{
    const unsigned char *bytes = (const unsigned char *)data;
    size_t text_len;

    if ((bytes == NULL && len > 0u) || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    out[0] = '\0';
    if (len == 0u) {
        return 0;
    }
    text_len = len;
    while (text_len > 0u && (bytes[text_len - 1u] == '\r' || bytes[text_len - 1u] == '\n')) {
        text_len--;
    }
    if (text_len >= 2u && toupper(bytes[0]) == 'A' && toupper(bytes[1]) == 'T') {
        (void)snprintf(out, out_size, "AT command");
        return 0;
    }
    if (text_len == 2u && toupper(bytes[0]) == 'O' && toupper(bytes[1]) == 'K') {
        (void)snprintf(out, out_size, "AT response OK");
        return 0;
    }
    if (len >= 4u) {
        uint16_t expected = (uint16_t)bytes[len - 2u] | ((uint16_t)bytes[len - 1u] << 8u);
        uint16_t actual = lt_crc16_modbus(bytes, len - 2u);
        if (expected == actual) {
            unsigned func = bytes[1];
            if ((func & 0x80u) != 0u && len >= 5u) {
                (void)snprintf(out, out_size, "Modbus RTU addr=%u exception_func=%u code=%u",
                               (unsigned)bytes[0], func & 0x7fu, (unsigned)bytes[2]);
            } else {
                (void)snprintf(out, out_size, "Modbus RTU addr=%u func=%u len=%u",
                               (unsigned)bytes[0], func, (unsigned)len);
            }
            return 0;
        }
    }
    return 0;
}

static int st_capture_write_record(const st_session_t *session, const st_record_t *record)
{
    char encoded[ST_B64_MAX];
    char decoded[256];
    int rc;

    if (session == NULL || record == NULL || session->capture == NULL) {
        return 0;
    }
    rc = lt_base64_encode(record->data, record->len, encoded, sizeof(encoded));
    if (rc != 0) {
        return rc;
    }
    decoded[0] = '\0';
    if (record->decoded[0] != '\0') {
        lt_buf_t *tmp = NULL;
        if (lt_buf_new(128u, &tmp) == 0) {
            (void)lt_json_append_escaped(tmp, record->decoded);
            st_copy(decoded, sizeof(decoded), lt_buf_data(tmp));
            lt_buf_free(tmp);
        }
    }
    fprintf(session->capture,
            "{\"seq\":%llu,\"direction\":\"%s\",\"time_mono_ms\":%lld,\"time_wall_ms\":%lld,"
            "\"session\":\"%s\",\"path\":\"%s\",\"baud\":%d,\"data_b64\":\"%s\"",
            (unsigned long long)record->seq, st_record_direction_name(record->direction),
            (long long)record->time_mono_ms, (long long)record->time_wall_ms,
            session->id, session->path, session->config.baud, encoded);
    if (record->truncated) {
        fputs(",\"truncated\":true", session->capture);
    }
    if (decoded[0] != '\0') {
        fprintf(session->capture, ",\"decoded\":\"%s\"", decoded);
    }
    fputs("}\n", session->capture);
    fflush(session->capture);
    return ferror(session->capture) ? -EIO : 0;
}

int st_session_record(st_session_t *session, st_record_direction_t direction, const void *data, size_t len,
                      const st_record_t **out_record)
{
    st_record_t *record;
    size_t copy_len;
    int rc;

    if (session == NULL || (data == NULL && len > 0u)) {
        return -EINVAL;
    }
    record = st_session_next_record(session);
    record->seq = session->next_seq++;
    record->direction = direction;
    record->time_mono_ms = lt_time_monotonic_ms();
    record->time_wall_ms = lt_time_wall_ms();
    copy_len = len > ST_MAX_RECORD_DATA ? ST_MAX_RECORD_DATA : len;
    if (copy_len > 0u) {
        memcpy(record->data, data, copy_len);
    }
    record->len = copy_len;
    record->truncated = len > copy_len;
    (void)st_decode_frame(record->data, record->len, record->decoded, sizeof(record->decoded));
    rc = st_capture_write_record(session, record);
    if (out_record != NULL) {
        *out_record = record;
    }
    return rc;
}

int st_session_capture_start(st_session_t *session, const char *path)
{
    FILE *file;

    if (session == NULL || path == NULL || path[0] == '\0') {
        return -EINVAL;
    }
    if (session->capture != NULL) {
        return -EALREADY;
    }
    file = fopen(path, "a");
    if (file == NULL) {
        return -errno;
    }
    session->capture = file;
    st_copy(session->capture_path, sizeof(session->capture_path), path);
    return 0;
}

int st_session_capture_stop(st_session_t *session)
{
    int rc = 0;

    if (session == NULL) {
        return -EINVAL;
    }
    if (session->capture != NULL) {
        if (fclose(session->capture) != 0) {
            rc = -errno;
        }
        session->capture = NULL;
    }
    session->capture_path[0] = '\0';
    return rc;
}

static int st_append_config_json(const lt_serial_config_t *config, const lt_serial_rs485_t *rs485, lt_buf_t *out)
{
    int rc;

    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "baud", config->baud, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "data_bits", config->data_bits, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "parity", lt_serial_parity_name(config->parity), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "stop_bits", config->stop_bits, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "flow", lt_serial_flow_name(config->flow), true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "rs485", rs485 != NULL && rs485->enabled, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int st_append_record_json(const st_record_t *record, lt_buf_t *out)
{
    char encoded[ST_B64_MAX];
    int rc;

    rc = lt_base64_encode(record->data, record->len, encoded, sizeof(encoded));
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "seq", (int64_t)record->seq, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "direction", st_record_direction_name(record->direction), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "time_mono_ms", record->time_mono_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "time_wall_ms", record->time_wall_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "data_b64", encoded, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "truncated", record->truncated, true);
    if (record->decoded[0] != '\0') {
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "decoded", record->decoded, true);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int st_session_append_json(const st_session_t *session, bool include_history, lt_buf_t *out)
{
    int rc;
    size_t i;

    if (session == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "id", session->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", session->name, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "path", session->path, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", st_session_state_name(session->state), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "next_seq", (int64_t)session->next_seq, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "capturing", session->capture != NULL, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "error", session->error, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"config\":");
    rc = rc != 0 ? rc : st_append_config_json(&session->config, &session->rs485, out);
    if (include_history) {
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"history\":[");
        for (i = 0u; rc == 0 && i < session->history_count; i++) {
            size_t index = (session->history_start + i) % ST_MAX_HISTORY;
            if (i > 0u) {
                rc = lt_buf_append_cstr(out, ",");
            }
            rc = rc != 0 ? rc : st_append_record_json(&session->history[index], out);
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int st_manager_ports_json(lt_buf_t *out)
{
    char paths[64][LT_SERIAL_PATH_MAX];
    size_t count = 0u;
    size_t i;
    int rc;

    if (out == NULL) {
        return -EINVAL;
    }
    rc = lt_serial_list(paths, sizeof(paths) / sizeof(paths[0]), &count);
    if (rc == -ENOSPC) {
        rc = 0;
    }
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(out, "{\"ports\":[");
    for (i = 0u; rc == 0 && i < count; i++) {
        if (i > 0u) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_json_append_string(out, paths[i]);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int st_manager_profiles_json(const st_manager_t *manager, lt_buf_t *out)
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
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", manager->profiles[i].name, false);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"config\":");
        rc = rc != 0 ? rc : st_append_config_json(&manager->profiles[i].config, &manager->profiles[i].rs485, out);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int st_manager_sessions_json(const st_manager_t *manager, lt_buf_t *out)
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
        rc = rc != 0 ? rc : st_session_append_json(&manager->sessions[i], false, out);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int st_record_event_json(const st_session_t *session, const st_record_t *record,
                         const char *event, lt_buf_t *out)
{
    int rc;

    if (session == NULL || record == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "event", event == NULL ? "rx" : event, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "session_id", session->id, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"record\":");
    rc = rc != 0 ? rc : st_append_record_json(record, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int st_status_event_json(const st_session_t *session, const char *message, lt_buf_t *out)
{
    int rc;

    if (session == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "event", "status", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "session_id", session->id, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "state", st_session_state_name(session->state), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "message", message == NULL ? "" : message, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"session\":");
    rc = rc != 0 ? rc : st_session_append_json(session, false, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}
