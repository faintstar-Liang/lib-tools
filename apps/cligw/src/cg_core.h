#ifndef CG_CORE_H
#define CG_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/loop.h>
#include <tools/ring.h>
#include <tools/telnet.h>

#define CG_VERSION "0.1.0"
#define CG_MAX_PROFILES 16
#define CG_MAX_SESSIONS 32
#define CG_MAX_NAME 64
#define CG_MAX_HOST 256
#define CG_MAX_PROMPT 160
#define CG_TOKEN_LEN 33
#define CG_HISTORY_SIZE (64u * 1024u)
#define CG_EXPECT_BEFORE 2048
#define CG_EXPECT_MATCH 512

typedef enum cg_session_state {
    CG_SESSION_CLOSED = 0,
    CG_SESSION_CONNECTING = 1,
    CG_SESSION_OPEN = 2,
    CG_SESSION_ERROR = 3
} cg_session_state_t;

typedef struct cg_profile {
    char name[CG_MAX_NAME];
    char host[CG_MAX_HOST];
    uint16_t port;
    char prompt_regex[CG_MAX_PROMPT];
    int connect_timeout_ms;
    int idle_timeout_ms;
    bool auto_reconnect;
} cg_profile_t;

typedef struct cg_expect_result {
    bool matched;
    bool truncated;
    char before[CG_EXPECT_BEFORE];
    char match[CG_EXPECT_MATCH];
} cg_expect_result_t;

typedef struct cg_session {
    char id[CG_MAX_NAME];
    char name[CG_MAX_NAME];
    cg_profile_t profile;
    cg_session_state_t state;
    int upstream_fd;
    lt_fd_t *upstream_watch;
    lt_telnet_t *telnet;
    lt_buf_t *upstream_out;
    lt_ring_t *history;
    uint64_t next_seq;
    int64_t created_ms;
    int64_t updated_ms;
    size_t attached_clients;
    char error[160];
} cg_session_t;

typedef struct cg_manager {
    cg_profile_t profiles[CG_MAX_PROFILES];
    size_t profile_count;
    cg_session_t sessions[CG_MAX_SESSIONS];
    size_t session_count;
    char token[CG_TOKEN_LEN];
    bool token_enabled;
    unsigned long next_session;
} cg_manager_t;

void cg_manager_init(cg_manager_t *manager, const char *token_option);
void cg_manager_close(cg_manager_t *manager);
void cg_make_token(char out[CG_TOKEN_LEN]);
int cg_manager_set_token(cg_manager_t *manager, const char *token_option);
bool cg_token_ok(const cg_manager_t *manager, const char *token);
int cg_manager_add_profile(cg_manager_t *manager, const cg_profile_t *profile);
int cg_manager_add_profile_spec(cg_manager_t *manager, const char *spec, const char *prompt_regex);
cg_profile_t *cg_profile_find(cg_manager_t *manager, const char *name);
cg_session_t *cg_session_find(cg_manager_t *manager, const char *name_or_id);
int cg_session_create(cg_manager_t *manager, const char *profile_name,
                      const char *session_name, cg_session_t **out_session);
void cg_session_runtime_close(cg_session_t *session, cg_session_state_t state, const char *reason);
void cg_session_set_state(cg_session_t *session, cg_session_state_t state, const char *message);
int cg_session_append_output(cg_session_t *session, const void *data, size_t len, uint64_t *out_seq);
uint64_t cg_session_history_mark(const cg_session_t *session);
int cg_session_expect_regex(const cg_session_t *session, const char *pattern,
                            uint64_t since_mark, cg_expect_result_t *out_result);
int cg_profile_append_json(const cg_profile_t *profile, lt_buf_t *out);
int cg_session_append_json(const cg_session_t *session, bool include_history, lt_buf_t *out);
int cg_manager_profiles_json(const cg_manager_t *manager, lt_buf_t *out);
int cg_manager_sessions_json(const cg_manager_t *manager, lt_buf_t *out);
int cg_output_event_json(const cg_session_t *session, const void *data, size_t len,
                         uint64_t seq, lt_buf_t *out);
int cg_status_event_json(const cg_session_t *session, const char *message, lt_buf_t *out);
const char *cg_session_state_name(cg_session_state_t state);

#endif
