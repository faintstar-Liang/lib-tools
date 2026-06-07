#ifndef SERIAL_CORE_H
#define SERIAL_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <tools/buf.h>
#include <tools/loop.h>
#include <tools/serial.h>

#define ST_VERSION "0.1.0"
#define ST_MAX_SESSIONS 16
#define ST_MAX_PROFILES 16
#define ST_MAX_MACROS 64
#define ST_MAX_HISTORY 512
#define ST_MAX_RECORD_DATA 512
#define ST_B64_MAX (((ST_MAX_RECORD_DATA + 2u) / 3u) * 4u + 1u)
#define ST_MAX_NAME 64
#define ST_TOKEN_LEN 33

typedef enum st_session_state {
    ST_SESSION_CLOSED = 0,
    ST_SESSION_OPEN = 1,
    ST_SESSION_ERROR = 2
} st_session_state_t;

typedef enum st_record_direction {
    ST_RECORD_RX = 1,
    ST_RECORD_TX = 2,
    ST_RECORD_STATUS = 3
} st_record_direction_t;

typedef struct st_profile {
    char name[ST_MAX_NAME];
    lt_serial_config_t config;
    lt_serial_rs485_t rs485;
} st_profile_t;

typedef struct st_macro {
    char name[ST_MAX_NAME];
    unsigned char data[ST_MAX_RECORD_DATA];
    size_t len;
} st_macro_t;

typedef struct st_record {
    uint64_t seq;
    st_record_direction_t direction;
    int64_t time_mono_ms;
    int64_t time_wall_ms;
    unsigned char data[ST_MAX_RECORD_DATA];
    size_t len;
    bool truncated;
    char decoded[160];
} st_record_t;

typedef struct st_session {
    char id[16];
    char name[ST_MAX_NAME];
    char path[LT_SERIAL_PATH_MAX];
    char token[ST_TOKEN_LEN];
    lt_serial_config_t config;
    lt_serial_rs485_t rs485;
    st_session_state_t state;
    lt_serial_t *serial;
    lt_fd_t *watch;
    uint64_t next_seq;
    st_record_t history[ST_MAX_HISTORY];
    size_t history_start;
    size_t history_count;
    FILE *capture;
    char capture_path[512];
    char error[160];
} st_session_t;

typedef struct st_manager {
    st_session_t sessions[ST_MAX_SESSIONS];
    size_t session_count;
    st_profile_t profiles[ST_MAX_PROFILES];
    size_t profile_count;
    st_macro_t macros[ST_MAX_MACROS];
    size_t macro_count;
    char allow_globs[8][LT_SERIAL_PATH_MAX];
    size_t allow_glob_count;
} st_manager_t;

void st_manager_init(st_manager_t *manager);
void st_manager_close(st_manager_t *manager);
void st_serial_config_default(lt_serial_config_t *config);
bool st_path_allowed(const st_manager_t *manager, const char *path);
int st_manager_add_profile(st_manager_t *manager, const char *name, const lt_serial_config_t *config,
                           const lt_serial_rs485_t *rs485);
int st_manager_delete_profile(st_manager_t *manager, const char *name);
int st_manager_add_macro_text(st_manager_t *manager, const char *name, const char *text);
int st_manager_add_macro_hex(st_manager_t *manager, const char *name, const char *hex);
const st_macro_t *st_manager_find_macro(const st_manager_t *manager, const char *name);
int st_session_create(st_manager_t *manager, const char *path, const char *name,
                      const lt_serial_config_t *config, st_session_t **out_session);
st_session_t *st_session_find(st_manager_t *manager, const char *id);
int st_session_open(st_manager_t *manager, st_session_t *session);
void st_session_close(st_session_t *session, const char *reason);
int st_session_record(st_session_t *session, st_record_direction_t direction, const void *data, size_t len,
                      const st_record_t **out_record);
int st_session_capture_start(st_session_t *session, const char *path);
int st_session_capture_stop(st_session_t *session);
int st_session_append_json(const st_session_t *session, bool include_history, lt_buf_t *out);
int st_manager_ports_json(lt_buf_t *out);
int st_manager_profiles_json(const st_manager_t *manager, lt_buf_t *out);
int st_manager_sessions_json(const st_manager_t *manager, lt_buf_t *out);
int st_record_event_json(const st_session_t *session, const st_record_t *record,
                         const char *event, lt_buf_t *out);
int st_status_event_json(const st_session_t *session, const char *message, lt_buf_t *out);
int st_decode_frame(const void *data, size_t len, char *out, size_t out_size);
const char *st_session_state_name(st_session_state_t state);
const char *st_record_direction_name(st_record_direction_t direction);
void st_make_token(char out[ST_TOKEN_LEN]);

#endif
