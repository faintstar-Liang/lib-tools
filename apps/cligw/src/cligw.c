#include "cg_core.h"

#include <tools/tools.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef CG_WEB_ROOT
#define CG_WEB_ROOT "apps/cligw/web"
#endif

#define CG_MAX_CLIENTS 128
#define CG_READ_LIMIT (128u * 1024u)
#define CG_OUT_LIMIT (1024u * 1024u)
#define CG_WS_PAYLOAD_LIMIT 8192u

typedef struct cg_client cg_client_t;

typedef struct cg_server {
    lt_loop_t *loop;
    int http_fd;
    int telnet_fd;
    lt_fd_t *http_watch;
    lt_fd_t *telnet_watch;
    lt_timer_t *tick_timer;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    cg_manager_t manager;
    cg_client_t *clients;
    size_t client_count;
    char host[64];
    uint16_t http_port;
    uint16_t telnet_port;
} cg_server_t;

typedef enum cg_client_kind {
    CG_CLIENT_HTTP = 1,
    CG_CLIENT_TELNET = 2
} cg_client_kind_t;

typedef enum cg_telnet_mode {
    CG_TELNET_PRELUDE = 0,
    CG_TELNET_ATTACHED = 1
} cg_telnet_mode_t;

struct cg_client {
    cg_server_t *server;
    cg_client_kind_t kind;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    bool websocket;
    bool close_after_write;
    bool authorized;
    lt_telnet_t *telnet;
    cg_telnet_mode_t telnet_mode;
    char session_id[CG_MAX_NAME];
    bool expect_active;
    cg_session_t *expect_session;
    uint64_t expect_mark;
    int64_t expect_start_ms;
    int64_t expect_deadline_ms;
    char expect_pattern[CG_MAX_PROMPT];
    cg_client_t *next;
};

typedef struct cg_url {
    char host[256];
    uint16_t port;
    char path[1024];
} cg_url_t;

static void cg_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s serve [--config file] [--bind HOST] [--http-port N] [--telnet-port N]\n"
            "      [--token off|auto|TOKEN] [--profile name=host:port] [--prompt REGEX]\n"
            "  %s sessions --server http://host:8084 [--token TOKEN]\n"
            "  %s expect --server http://host:8084 --session NAME --send CMD --expect REGEX [--timeout MS] [--token TOKEN]\n",
            program, program, program);
}

static const char *cg_arg_value(int argc, char **argv, int *index, const char *name)
{
    const char *arg = argv[*index];
    size_t len = strlen(name);

    if (strncmp(arg, name, len) == 0 && arg[len] == '=') {
        return arg + len + 1u;
    }
    if (strcmp(arg, name) == 0 && *index + 1 < argc) {
        (*index)++;
        return argv[*index];
    }
    return NULL;
}

static int cg_parse_u16_text(const char *text, uint16_t *out)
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

static void cg_client_refresh(cg_client_t *client)
{
    uint32_t events = LT_FD_READABLE;

    if (client == NULL || client->watch == NULL) {
        return;
    }
    if (lt_buf_size(client->out) > 0u) {
        events |= LT_FD_WRITABLE;
    }
    (void)lt_fd_update(client->watch, events);
}

static cg_session_t *cg_client_session(cg_client_t *client)
{
    if (client == NULL || client->session_id[0] == '\0') {
        return NULL;
    }
    return cg_session_find(&client->server->manager, client->session_id);
}

static void cg_client_detach(cg_client_t *client)
{
    cg_session_t *session = cg_client_session(client);

    if (session != NULL && session->attached_clients > 0u) {
        session->attached_clients--;
    }
    client->session_id[0] = '\0';
}

static void cg_client_destroy(cg_client_t *client)
{
    cg_client_t **cursor;
    cg_server_t *server;

    if (client == NULL) {
        return;
    }
    server = client->server;
    cg_client_detach(client);
    if (server != NULL) {
        cursor = &server->clients;
        while (*cursor != NULL) {
            if (*cursor == client) {
                *cursor = client->next;
                server->client_count--;
                break;
            }
            cursor = &(*cursor)->next;
        }
    }
    if (client->watch != NULL) {
        lt_fd_free(client->watch);
    }
    if (client->fd >= 0) {
        close(client->fd);
    }
    lt_telnet_free(client->telnet);
    lt_buf_free(client->in);
    lt_buf_free(client->out);
    free(client);
}

static int cg_read_file_all(const char *path, lt_buf_t *out)
{
    struct stat st;
    int fd;
    char chunk[8192];

    if (path == NULL || out == NULL) {
        return -EINVAL;
    }
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 1024 * 1024) {
        return -ENOENT;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -errno;
    }
    for (;;) {
        ssize_t n = read(fd, chunk, sizeof(chunk));
        if (n < 0) {
            int rc;
            if (errno == EINTR) {
                continue;
            }
            rc = -errno;
            close(fd);
            return rc;
        }
        if (n == 0) {
            break;
        }
        if (lt_buf_append(out, chunk, (size_t)n) != 0) {
            close(fd);
            return -ENOMEM;
        }
    }
    close(fd);
    return 0;
}

static int cg_send_error(cg_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static int cg_send_json(cg_client_t *client, int status, lt_buf_t *json)
{
    int rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8",
                                          (uint64_t)lt_buf_size(json), NULL);

    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static int cg_send_static(cg_client_t *client, const lt_http_request_t *request)
{
    const char *url_path = request->path;
    char relative[1024];
    char path[1400];
    lt_buf_t *body = NULL;
    int rc;

    if (strcmp(url_path, "/") == 0) {
        url_path = "/index.html";
    }
    if (url_path[0] == '/') {
        url_path++;
    }
    if (lt_path_normalize_relative(url_path, relative, sizeof(relative)) != 0 ||
        lt_path_join_under_root(CG_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return cg_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(4096u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = cg_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return cg_send_error(client, 404, "file not found");
    }
    rc = lt_http_append_response_head(client->out, 200, lt_path_mime_type(path),
                                      (uint64_t)lt_buf_size(body), NULL);
    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    lt_buf_free(body);
    return rc;
}

static bool cg_request_authorized(cg_server_t *server, const lt_http_request_t *request)
{
    const char *header;
    char token[CG_TOKEN_LEN] = "";

    if (server == NULL || !server->manager.token_enabled) {
        return true;
    }
    header = lt_http_get_header(request, "X-Cligw-Token");
    if (cg_token_ok(&server->manager, header)) {
        return true;
    }
    if (lt_http_query_get(request->query, "token", token, sizeof(token)) == 0 &&
        cg_token_ok(&server->manager, token)) {
        return true;
    }
    return false;
}

static void cg_broadcast_status(cg_server_t *server, cg_session_t *session, const char *message);

static void cg_upstream_refresh(cg_session_t *session)
{
    uint32_t events = LT_FD_READABLE;

    if (session == NULL || session->upstream_watch == NULL) {
        return;
    }
    if (session->state == CG_SESSION_CONNECTING ||
        (session->upstream_out != NULL && lt_buf_size(session->upstream_out) > 0u)) {
        events |= LT_FD_WRITABLE;
    }
    (void)lt_fd_update(session->upstream_watch, events);
}

static int cg_upstream_open(cg_server_t *server, cg_session_t *session);

static int cg_session_send(cg_server_t *server, cg_session_t *session, const void *data, size_t len)
{
    int rc;

    if (server == NULL || session == NULL || (data == NULL && len > 0u)) {
        return -EINVAL;
    }
    if (session->upstream_fd < 0) {
        rc = cg_upstream_open(server, session);
        if (rc != 0) {
            return rc;
        }
    }
    if (lt_buf_size(session->upstream_out) + len * 2u > CG_OUT_LIMIT) {
        return -ENOBUFS;
    }
    rc = lt_telnet_append_escaped(session->upstream_out, data, len);
    if (rc != 0) {
        return rc;
    }
    cg_upstream_refresh(session);
    return 0;
}

static void cg_broadcast_output(cg_server_t *server, cg_session_t *session,
                                const void *data, size_t len, uint64_t seq)
{
    cg_client_t *client;
    lt_buf_t *json = NULL;

    if (server == NULL || session == NULL || (data == NULL && len > 0u)) {
        return;
    }
    for (client = server->clients; client != NULL; client = client->next) {
        if (strcmp(client->session_id, session->id) != 0 &&
            strcmp(client->session_id, session->name) != 0) {
            continue;
        }
        if (client->kind == CG_CLIENT_TELNET && client->telnet_mode == CG_TELNET_ATTACHED) {
            (void)lt_telnet_append_escaped(client->out, data, len);
            if (lt_buf_size(client->out) > CG_OUT_LIMIT) {
                client->close_after_write = true;
            }
            cg_client_refresh(client);
        } else if (client->websocket) {
            if (json == NULL && lt_buf_new(1024u, &json) == 0) {
                (void)cg_output_event_json(session, data, len, seq, json);
            }
            if (json != NULL) {
                (void)lt_ws_append_text(client->out, lt_buf_data(json));
                if (lt_buf_size(client->out) > CG_OUT_LIMIT) {
                    client->close_after_write = true;
                }
                cg_client_refresh(client);
            }
        }
    }
    lt_buf_free(json);
}

static void cg_broadcast_status(cg_server_t *server, cg_session_t *session, const char *message)
{
    cg_client_t *client;
    lt_buf_t *json = NULL;

    if (server == NULL || session == NULL) {
        return;
    }
    for (client = server->clients; client != NULL; client = client->next) {
        if (!client->websocket ||
            (strcmp(client->session_id, session->id) != 0 &&
             strcmp(client->session_id, session->name) != 0)) {
            continue;
        }
        if (json == NULL && lt_buf_new(1024u, &json) == 0) {
            (void)cg_status_event_json(session, message, json);
        }
        if (json != NULL) {
            (void)lt_ws_append_text(client->out, lt_buf_data(json));
            cg_client_refresh(client);
        }
    }
    lt_buf_free(json);
}

static int cg_upstream_flush(cg_session_t *session)
{
    while (session->upstream_out != NULL && lt_buf_size(session->upstream_out) > 0u) {
        ssize_t n = write(session->upstream_fd, lt_buf_data(session->upstream_out),
                          lt_buf_size(session->upstream_out));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return 0;
            }
            return -errno;
        }
        if (n == 0) {
            return -EPIPE;
        }
        (void)lt_buf_consume(session->upstream_out, (size_t)n);
    }
    return 0;
}

static void cg_upstream_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    cg_server_t *server = (cg_server_t *)user_data;
    cg_session_t *session = NULL;
    size_t i;
    char raw[4096];
    lt_buf_t *payload = NULL;
    lt_buf_t *reply = NULL;

    (void)loop;
    (void)watch;
    if (server == NULL) {
        return;
    }
    for (i = 0u; i < server->manager.session_count; i++) {
        if (server->manager.sessions[i].upstream_fd == fd) {
            session = &server->manager.sessions[i];
            break;
        }
    }
    if (session == NULL) {
        return;
    }
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        cg_session_runtime_close(session, CG_SESSION_ERROR, "upstream disconnected");
        cg_broadcast_status(server, session, "upstream disconnected");
        return;
    }
    if (session->state == CG_SESSION_CONNECTING && (events & LT_FD_WRITABLE) != 0u) {
        int err = 0;
        socklen_t err_len = sizeof(err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0 || err != 0) {
            cg_session_runtime_close(session, CG_SESSION_ERROR, err == 0 ? "connect failed" : strerror(err));
            cg_broadcast_status(server, session, "connect failed");
            return;
        }
        cg_session_set_state(session, CG_SESSION_OPEN, NULL);
        cg_broadcast_status(server, session, "connected");
    }
    if ((events & LT_FD_WRITABLE) != 0u && cg_upstream_flush(session) != 0) {
        cg_session_runtime_close(session, CG_SESSION_ERROR, "upstream write failed");
        cg_broadcast_status(server, session, "upstream write failed");
        return;
    }
    if ((events & LT_FD_READABLE) != 0u) {
        if (lt_buf_new(4096u, &payload) != 0 || lt_buf_new(256u, &reply) != 0) {
            lt_buf_free(payload);
            lt_buf_free(reply);
            return;
        }
        for (;;) {
            ssize_t n = read(fd, raw, sizeof(raw));
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                cg_session_runtime_close(session, CG_SESSION_ERROR, "upstream read failed");
                cg_broadcast_status(server, session, "upstream read failed");
                lt_buf_free(payload);
                lt_buf_free(reply);
                return;
            }
            if (n == 0) {
                cg_session_runtime_close(session, CG_SESSION_ERROR, "upstream EOF");
                cg_broadcast_status(server, session, "upstream EOF");
                lt_buf_free(payload);
                lt_buf_free(reply);
                return;
            }
            lt_buf_clear(payload);
            lt_buf_clear(reply);
            if (lt_telnet_feed(session->telnet, raw, (size_t)n, payload, reply) != 0) {
                continue;
            }
            if (lt_buf_size(reply) > 0u) {
                (void)lt_buf_append(session->upstream_out, lt_buf_data(reply), lt_buf_size(reply));
            }
            if (lt_buf_size(payload) > 0u) {
                uint64_t seq = 0u;
                if (cg_session_append_output(session, lt_buf_data(payload), lt_buf_size(payload), &seq) == 0) {
                    cg_broadcast_output(server, session, lt_buf_data(payload), lt_buf_size(payload), seq);
                }
            }
        }
        lt_buf_free(payload);
        lt_buf_free(reply);
    }
    cg_upstream_refresh(session);
}

static int cg_upstream_open(cg_server_t *server, cg_session_t *session)
{
    int fd = -1;
    int rc;

    if (server == NULL || session == NULL) {
        return -EINVAL;
    }
    if (session->upstream_fd >= 0) {
        return 0;
    }
    rc = lt_tcp_connect(session->profile.host, session->profile.port, true, &fd);
    if (rc != 0) {
        cg_session_set_state(session, CG_SESSION_ERROR, lt_strerror(rc));
        return rc;
    }
    session->upstream_fd = fd;
    cg_session_set_state(session, CG_SESSION_CONNECTING, NULL);
    rc = lt_fd_watch(server->loop, fd, LT_FD_READABLE | LT_FD_WRITABLE,
                     cg_upstream_cb, server, &session->upstream_watch);
    if (rc != 0) {
        cg_session_runtime_close(session, CG_SESSION_ERROR, "watch failed");
        return rc;
    }
    cg_broadcast_status(server, session, "connecting");
    return 0;
}

static int cg_send_health(cg_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc;

    rc = lt_buf_new(512u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "name", "cligw", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "version", CG_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "profiles", (int64_t)client->server->manager.profile_count, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "sessions", (int64_t)client->server->manager.session_count, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "token_enabled", client->server->manager.token_enabled, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"capabilities\":[\"web\",\"websocket\",\"telnet-gateway\",\"rest-expect\"]}");
    if (rc == 0) {
        rc = cg_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int cg_send_manager_json(cg_client_t *client, int (*fn)(const cg_manager_t *, lt_buf_t *))
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(4096u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = fn(&client->server->manager, json);
    if (rc == 0) {
        rc = cg_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int cg_handle_session_create(cg_client_t *client, const char *body)
{
    char profile[CG_MAX_NAME] = "";
    char name[CG_MAX_NAME] = "";
    cg_session_t *session = NULL;
    lt_buf_t *json = NULL;
    int rc;

    (void)lt_json_get_string(body, "profile", profile, sizeof(profile));
    (void)lt_json_get_string(body, "name", name, sizeof(name));
    if (profile[0] == '\0') {
        return cg_send_error(client, 400, "missing profile");
    }
    rc = cg_session_create(&client->server->manager, profile, name, &session);
    if (rc != 0) {
        return cg_send_error(client, rc == -ENOENT ? 404 : 400, lt_strerror(rc));
    }
    (void)cg_upstream_open(client->server, session);
    rc = lt_buf_new(4096u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = cg_session_append_json(session, true, json);
    if (rc == 0) {
        rc = cg_send_json(client, 201, json);
    }
    lt_buf_free(json);
    return rc;
}

static int cg_send_session_json(cg_client_t *client, cg_session_t *session)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(8192u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = cg_session_append_json(session, true, json);
    if (rc == 0) {
        rc = cg_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int cg_parse_send_body(const char *body, unsigned char *out, size_t out_size, size_t *out_len)
{
    char text[4096] = "";
    char b64[8192] = "";

    if (body == NULL || out == NULL || out_len == NULL) {
        return -EINVAL;
    }
    if (lt_json_get_string(body, "text", text, sizeof(text)) == 0 ||
        lt_json_get_string(body, "send", text, sizeof(text)) == 0) {
        size_t len = strlen(text);
        if (len > out_size) {
            return -ENOSPC;
        }
        memcpy(out, text, len);
        *out_len = len;
        return 0;
    }
    if (lt_json_get_string(body, "data_b64", b64, sizeof(b64)) == 0) {
        return lt_base64_decode(b64, out, out_size, out_len);
    }
    return -EINVAL;
}

static int cg_expect_append_response(cg_client_t *client, cg_expect_result_t *result,
                                     bool timeout, int64_t duration_ms)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(4096u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "matched", result != NULL && result->matched, false);
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "timeout", timeout, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "truncated", result != NULL && result->truncated, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "duration_ms", duration_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "before", result == NULL ? "" : result->before, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "match", result == NULL ? "" : result->match, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = cg_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int cg_handle_expect(cg_client_t *client, cg_session_t *session, const char *body)
{
    char pattern[CG_MAX_PROMPT] = "";
    unsigned char data[4096];
    size_t len = 0u;
    int64_t timeout = 3000;
    cg_expect_result_t result;
    uint64_t mark;
    int rc;

    (void)lt_json_get_string(body, "expect", pattern, sizeof(pattern));
    if (pattern[0] == '\0') {
        (void)lt_json_get_string(body, "regex", pattern, sizeof(pattern));
    }
    if (pattern[0] == '\0') {
        (void)snprintf(pattern, sizeof(pattern), "%s", session->profile.prompt_regex);
    }
    (void)lt_json_get_int64(body, "timeout_ms", &timeout);
    if (timeout < 0) {
        timeout = 0;
    }
    if (timeout > 60000) {
        timeout = 60000;
    }
    mark = cg_session_history_mark(session);
    rc = cg_parse_send_body(body, data, sizeof(data), &len);
    if (rc == 0 && len > 0u) {
        rc = cg_session_send(client->server, session, data, len);
        if (rc != 0) {
            return cg_send_error(client, 400, lt_strerror(rc));
        }
    }
    rc = cg_session_expect_regex(session, pattern, mark, &result);
    if (rc == 0) {
        return cg_expect_append_response(client, &result, false, 0);
    }
    if (timeout == 0) {
        memset(&result, 0, sizeof(result));
        return cg_expect_append_response(client, &result, true, 0);
    }
    client->expect_active = true;
    client->expect_session = session;
    client->expect_mark = mark;
    client->expect_start_ms = lt_time_monotonic_ms();
    client->expect_deadline_ms = client->expect_start_ms + timeout;
    (void)snprintf(client->expect_pattern, sizeof(client->expect_pattern), "%s", pattern);
    client->close_after_write = false;
    return 0;
}

static int cg_handle_session_action(cg_client_t *client, const char *session_id,
                                    const char *action, const char *body)
{
    cg_session_t *session = cg_session_find(&client->server->manager, session_id);
    int rc = 0;

    if (session == NULL) {
        return cg_send_error(client, 404, "session not found");
    }
    if (strcmp(action, "send") == 0) {
        unsigned char data[4096];
        size_t len = 0u;

        rc = cg_parse_send_body(body, data, sizeof(data), &len);
        rc = rc != 0 ? rc : cg_session_send(client->server, session, data, len);
        if (rc != 0) {
            return cg_send_error(client, 400, lt_strerror(rc));
        }
        return cg_send_session_json(client, session);
    }
    if (strcmp(action, "expect") == 0) {
        return cg_handle_expect(client, session, body);
    }
    if (strcmp(action, "close") == 0) {
        cg_session_runtime_close(session, CG_SESSION_CLOSED, "closed");
        cg_broadcast_status(client->server, session, "closed");
        return cg_send_session_json(client, session);
    }
    return cg_send_error(client, 404, "unknown action");
}

static int cg_ws_send_snapshot(cg_client_t *client, cg_session_t *session)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(8192u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "event", "snapshot", false);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"session\":");
    rc = rc != 0 ? rc : cg_session_append_json(session, true, json);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = lt_ws_append_text(client->out, lt_buf_data(json));
    }
    lt_buf_free(json);
    return rc;
}

static int cg_upgrade_ws(cg_client_t *client, const lt_http_request_t *request)
{
    const char *key = lt_http_get_header(request, "Sec-WebSocket-Key");
    const char *session_id = request->path + strlen("/ws/sessions/");
    cg_session_t *session;
    int rc;

    if (key == NULL) {
        return cg_send_error(client, 400, "missing websocket key");
    }
    if (!cg_request_authorized(client->server, request)) {
        return cg_send_error(client, 403, "token rejected");
    }
    session = cg_session_find(&client->server->manager, session_id);
    if (session == NULL) {
        return cg_send_error(client, 404, "session not found");
    }
    client->websocket = true;
    client->close_after_write = false;
    (void)snprintf(client->session_id, sizeof(client->session_id), "%s", session->id);
    session->attached_clients++;
    rc = lt_ws_append_handshake_response(client->out, key);
    rc = rc != 0 ? rc : cg_ws_send_snapshot(client, session);
    return rc;
}

static int cg_handle_request(cg_client_t *client, const lt_http_request_t *request, const char *body)
{
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return cg_send_health(client);
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/ws/sessions/", 13u) == 0) {
        return cg_upgrade_ws(client, request);
    }
    if (strcmp(request->method, "GET") == 0 && (strcmp(request->path, "/") == 0 ||
                                                strncmp(request->path, "/assets/", 8u) == 0)) {
        return cg_send_static(client, request);
    }
    if (!cg_request_authorized(client->server, request)) {
        return cg_send_error(client, 403, "token rejected");
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/profiles") == 0) {
        return cg_send_manager_json(client, cg_manager_profiles_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/sessions") == 0) {
        return cg_send_manager_json(client, cg_manager_sessions_json);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/sessions") == 0) {
        return cg_handle_session_create(client, body);
    }
    if (strncmp(request->path, "/api/sessions/", 14u) == 0) {
        const char *rest = request->path + 14u;
        const char *slash = strchr(rest, '/');
        char id[CG_MAX_NAME];
        char action[64] = "";
        size_t id_len = slash == NULL ? strlen(rest) : (size_t)(slash - rest);

        if (id_len == 0u || id_len >= sizeof(id)) {
            return cg_send_error(client, 400, "bad session id");
        }
        memcpy(id, rest, id_len);
        id[id_len] = '\0';
        if (slash == NULL) {
            if (strcmp(request->method, "GET") == 0) {
                cg_session_t *session = cg_session_find(&client->server->manager, id);
                return session == NULL ? cg_send_error(client, 404, "session not found") :
                                         cg_send_session_json(client, session);
            }
            return cg_send_error(client, 404, "missing action");
        }
        (void)snprintf(action, sizeof(action), "%s", slash + 1u);
        if (strcmp(request->method, "POST") == 0) {
            return cg_handle_session_action(client, id, action, body);
        }
    }
    if (strcmp(request->method, "GET") == 0) {
        return cg_send_static(client, request);
    }
    return cg_send_error(client, 405, "method not allowed");
}

static int cg_process_http(cg_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    const char *body;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in), &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return cg_send_error(client, 400, "bad request");
    }
    body = lt_buf_data(client->in) + request.body_offset;
    rc = cg_handle_request(client, &request, body);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static void cg_handle_ws_text(cg_client_t *client, const char *text)
{
    cg_session_t *session = cg_client_session(client);
    char event[64] = "";

    if (session == NULL || lt_json_get_string(text, "event", event, sizeof(event)) != 0) {
        return;
    }
    if (strcmp(event, "attach") == 0) {
        (void)cg_ws_send_snapshot(client, session);
    } else if (strcmp(event, "send_text") == 0) {
        char field[4096] = "";
        if (lt_json_get_string(text, "text", field, sizeof(field)) == 0) {
            (void)cg_session_send(client->server, session, field, strlen(field));
        }
    } else if (strcmp(event, "send_b64") == 0) {
        char field[8192] = "";
        unsigned char data[4096];
        size_t len = 0u;
        if (lt_json_get_string(text, "data_b64", field, sizeof(field)) == 0 &&
            lt_base64_decode(field, data, sizeof(data), &len) == 0) {
            (void)cg_session_send(client->server, session, data, len);
        }
    } else if (strcmp(event, "resize") == 0) {
        (void)cg_ws_send_snapshot(client, session);
    } else if (strcmp(event, "ping") == 0) {
        lt_buf_t *reply = NULL;
        if (lt_buf_new(128u, &reply) == 0) {
            (void)lt_buf_append_cstr(reply, "{");
            (void)lt_json_append_key_string(reply, "event", "pong", false);
            (void)lt_json_append_key_int(reply, "server_time_ms", lt_time_wall_ms(), true);
            (void)lt_buf_append_cstr(reply, "}");
            (void)lt_ws_append_text(client->out, lt_buf_data(reply));
            lt_buf_free(reply);
        }
    }
}

static int cg_process_ws(cg_client_t *client)
{
    while (lt_buf_size(client->in) > 0u) {
        lt_ws_frame_t frame;
        size_t consumed = 0u;
        unsigned char payload[CG_WS_PAYLOAD_LIMIT + 1u];
        size_t payload_len = 0u;
        int rc = lt_ws_parse_frame((const unsigned char *)lt_buf_data(client->in), lt_buf_size(client->in),
                                   &frame, &consumed);
        if (rc == -EAGAIN) {
            return 0;
        }
        if (rc != 0 || frame.payload_len > CG_WS_PAYLOAD_LIMIT) {
            return -EINVAL;
        }
        rc = lt_ws_copy_payload(&frame, (const unsigned char *)lt_buf_data(client->in),
                                payload, sizeof(payload) - 1u, &payload_len);
        if (rc != 0) {
            return rc;
        }
        payload[payload_len] = '\0';
        if (frame.opcode == LT_WS_TEXT) {
            cg_handle_ws_text(client, (const char *)payload);
        } else if (frame.opcode == LT_WS_BINARY) {
            cg_session_t *session = cg_client_session(client);
            if (session != NULL) {
                (void)cg_session_send(client->server, session, payload, payload_len);
            }
        } else if (frame.opcode == LT_WS_PING) {
            (void)lt_ws_append_pong(client->out, payload, payload_len);
        } else if (frame.opcode == LT_WS_CLOSE) {
            (void)lt_ws_append_close(client->out, 1000u, "bye");
            client->close_after_write = true;
        }
        (void)lt_buf_consume(client->in, consumed);
    }
    return 0;
}

static char *cg_line_end(char *data, size_t len)
{
    size_t i;

    for (i = 0u; i < len; i++) {
        if (data[i] == '\n') {
            data[i] = '\0';
            if (i > 0u && data[i - 1u] == '\r') {
                data[i - 1u] = '\0';
            }
            return data + i + 1u;
        }
    }
    return NULL;
}

static int cg_telnet_attach(cg_client_t *client, cg_session_t *session)
{
    lt_buf_t *snapshot = NULL;
    int rc;

    if (client == NULL || session == NULL) {
        return -EINVAL;
    }
    cg_client_detach(client);
    client->telnet_mode = CG_TELNET_ATTACHED;
    (void)snprintf(client->session_id, sizeof(client->session_id), "%s", session->id);
    session->attached_clients++;
    rc = lt_buf_appendf(client->out, "attached %s (%s)\r\n", session->name, cg_session_state_name(session->state));
    if (rc != 0) {
        return rc;
    }
    if (lt_buf_new(4096u, &snapshot) == 0) {
        if (lt_ring_snapshot(session->history, snapshot) == 0 && lt_buf_size(snapshot) > 0u) {
            (void)lt_telnet_append_escaped(client->out, lt_buf_data(snapshot), lt_buf_size(snapshot));
        }
        lt_buf_free(snapshot);
    }
    return 0;
}

static int cg_telnet_list(cg_client_t *client)
{
    size_t i;
    int rc = lt_buf_append_cstr(client->out, "sessions:\r\n");

    for (i = 0u; rc == 0 && i < client->server->manager.session_count; i++) {
        cg_session_t *session = &client->server->manager.sessions[i];
        rc = lt_buf_appendf(client->out, "  %s profile=%s state=%s attached=%u\r\n",
                            session->name, session->profile.name,
                            cg_session_state_name(session->state),
                            (unsigned)session->attached_clients);
    }
    return rc;
}

static int cg_telnet_prelude_command(cg_client_t *client, char *line)
{
    char *argv[5];
    int argc = 0;
    char *save = NULL;
    char *token;

    token = strtok_r(line, " \t", &save);
    while (token != NULL && argc < (int)(sizeof(argv) / sizeof(argv[0]))) {
        argv[argc++] = token;
        token = strtok_r(NULL, " \t", &save);
    }
    if (argc == 0) {
        return lt_buf_append_cstr(client->out, "cligw> ");
    }
    if (strcmp(argv[0], "quit") == 0 || strcmp(argv[0], "exit") == 0) {
        client->close_after_write = true;
        return lt_buf_append_cstr(client->out, "bye\r\n");
    }
    if (strcmp(argv[0], "token") == 0) {
        if (!client->server->manager.token_enabled) {
            client->authorized = true;
            return lt_buf_append_cstr(client->out, "token disabled\r\ncligw> ");
        }
        if (argc >= 2 && cg_token_ok(&client->server->manager, argv[1])) {
            client->authorized = true;
            return lt_buf_append_cstr(client->out, "ok\r\ncligw> ");
        }
        return lt_buf_append_cstr(client->out, "token rejected\r\ncligw> ");
    }
    if (!client->authorized) {
        return lt_buf_append_cstr(client->out, "token required: token TOKEN\r\ncligw> ");
    }
    if (strcmp(argv[0], "list") == 0) {
        int rc = cg_telnet_list(client);
        return rc != 0 ? rc : lt_buf_append_cstr(client->out, "cligw> ");
    }
    if (strcmp(argv[0], "attach") == 0 && argc >= 2) {
        cg_session_t *session = cg_session_find(&client->server->manager, argv[1]);
        if (session == NULL) {
            return lt_buf_append_cstr(client->out, "session not found\r\ncligw> ");
        }
        return cg_telnet_attach(client, session);
    }
    if (strcmp(argv[0], "open") == 0 && argc >= 3) {
        cg_session_t *session = NULL;
        int rc = cg_session_create(&client->server->manager, argv[1], argv[2], &session);
        if (rc != 0) {
            (void)lt_buf_appendf(client->out, "open failed: %s\r\ncligw> ", lt_strerror(rc));
            return 0;
        }
        (void)cg_upstream_open(client->server, session);
        return cg_telnet_attach(client, session);
    }
    return lt_buf_append_cstr(client->out, "commands: token TOKEN, open PROFILE SESSION, attach SESSION, list, quit\r\ncligw> ");
}

static int cg_process_telnet_prelude(cg_client_t *client, const void *data, size_t len)
{
    int rc;

    rc = lt_buf_append(client->in, data, len);
    if (rc != 0) {
        return rc;
    }
    while (lt_buf_size(client->in) > 0u && client->telnet_mode == CG_TELNET_PRELUDE) {
        char *line = lt_buf_mutable_data(client->in);
        char *after = cg_line_end(line, lt_buf_size(client->in));
        size_t consumed;

        if (after == NULL) {
            break;
        }
        consumed = (size_t)(after - line);
        rc = cg_telnet_prelude_command(client, line);
        (void)lt_buf_consume(client->in, consumed);
        if (rc != 0 || client->close_after_write) {
            return rc;
        }
    }
    return 0;
}

static int cg_process_telnet_payload(cg_client_t *client, const void *data, size_t len)
{
    cg_session_t *session;

    if (client->telnet_mode == CG_TELNET_PRELUDE) {
        return cg_process_telnet_prelude(client, data, len);
    }
    session = cg_client_session(client);
    if (session == NULL) {
        client->telnet_mode = CG_TELNET_PRELUDE;
        return lt_buf_append_cstr(client->out, "\r\nsession disappeared\r\ncligw> ");
    }
    return cg_session_send(client->server, session, data, len);
}

static int cg_process_telnet_read(cg_client_t *client, const void *data, size_t len)
{
    lt_buf_t *payload = NULL;
    lt_buf_t *reply = NULL;
    int rc;

    rc = lt_buf_new(512u, &payload);
    rc = rc != 0 ? rc : lt_buf_new(64u, &reply);
    if (rc != 0) {
        lt_buf_free(payload);
        return rc;
    }
    rc = lt_telnet_feed(client->telnet, data, len, payload, reply);
    if (rc == 0 && lt_buf_size(reply) > 0u) {
        rc = lt_buf_append(client->out, lt_buf_data(reply), lt_buf_size(reply));
    }
    if (rc == 0 && lt_buf_size(payload) > 0u) {
        rc = cg_process_telnet_payload(client, lt_buf_data(payload), lt_buf_size(payload));
    }
    lt_buf_free(payload);
    lt_buf_free(reply);
    return rc;
}

static void cg_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    cg_client_t *client = (cg_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        cg_client_destroy(client);
        return;
    }
    if ((events & LT_FD_READABLE) != 0u) {
        for (;;) {
            ssize_t n = read(fd, buf, sizeof(buf));
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                cg_client_destroy(client);
                return;
            }
            if (n == 0) {
                cg_client_destroy(client);
                return;
            }
            if (client->kind == CG_CLIENT_TELNET) {
                if (cg_process_telnet_read(client, buf, (size_t)n) != 0) {
                    cg_client_destroy(client);
                    return;
                }
            } else {
                if (lt_buf_size(client->in) + (size_t)n > CG_READ_LIMIT ||
                    lt_buf_append(client->in, buf, (size_t)n) != 0) {
                    cg_client_destroy(client);
                    return;
                }
            }
        }
        if (client->kind == CG_CLIENT_HTTP) {
            int rc = client->websocket ? cg_process_ws(client) : cg_process_http(client);
            if (rc != 0) {
                cg_client_destroy(client);
                return;
            }
        }
    }
    if ((events & LT_FD_WRITABLE) != 0u) {
        while (lt_buf_size(client->out) > 0u) {
            ssize_t n = write(fd, lt_buf_data(client->out), lt_buf_size(client->out));
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                cg_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && client->close_after_write) {
            cg_client_destroy(client);
            return;
        }
    }
    if (lt_buf_size(client->out) > CG_OUT_LIMIT) {
        cg_client_destroy(client);
        return;
    }
    cg_client_refresh(client);
}

static void cg_accept_one(cg_server_t *server, int fd, cg_client_kind_t kind)
{
    for (;;) {
        cg_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= CG_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (cg_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->kind = kind;
        client->fd = client_fd;
        client->authorized = !server->manager.token_enabled;
        if (lt_buf_new(4096u, &client->in) != 0 ||
            lt_buf_new(4096u, &client->out) != 0 ||
            (kind == CG_CLIENT_TELNET && lt_telnet_new(&client->telnet) != 0) ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, cg_client_cb, client, &client->watch) != 0) {
            cg_client_destroy(client);
            continue;
        }
        if (kind == CG_CLIENT_TELNET) {
            (void)lt_buf_append_cstr(client->out,
                                     "cligw telnet gateway\r\n"
                                     "commands: open PROFILE SESSION, attach SESSION, list, quit\r\n");
            if (server->manager.token_enabled) {
                (void)lt_buf_append_cstr(client->out, "token required: token TOKEN\r\n");
            }
            (void)lt_buf_append_cstr(client->out, "cligw> ");
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
        cg_client_refresh(client);
    }
}

static void cg_http_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    (void)loop;
    (void)watch;
    (void)events;
    cg_accept_one((cg_server_t *)user_data, fd, CG_CLIENT_HTTP);
}

static void cg_telnet_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    (void)loop;
    (void)watch;
    (void)events;
    cg_accept_one((cg_server_t *)user_data, fd, CG_CLIENT_TELNET);
}

static void cg_tick_cb(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    cg_server_t *server = (cg_server_t *)user_data;
    cg_client_t *client;
    int64_t now = lt_time_monotonic_ms();

    (void)loop;
    (void)timer;
    for (client = server->clients; client != NULL; client = client->next) {
        if (client->expect_active && client->expect_session != NULL) {
            cg_expect_result_t result;
            int rc = cg_session_expect_regex(client->expect_session, client->expect_pattern,
                                             client->expect_mark, &result);
            if (rc == 0) {
                client->expect_active = false;
                (void)cg_expect_append_response(client, &result, false, now - client->expect_start_ms);
                cg_client_refresh(client);
            } else if (now >= client->expect_deadline_ms) {
                memset(&result, 0, sizeof(result));
                client->expect_active = false;
                (void)cg_expect_append_response(client, &result, true, now - client->expect_start_ms);
                cg_client_refresh(client);
            }
        }
    }
}

static int cg_server_load_config(cg_server_t *server, const char *path)
{
    lt_config_t *config = NULL;
    const char *value;
    int ivalue;
    cg_profile_t profile;
    int rc;

    if (server == NULL || path == NULL) {
        return 0;
    }
    rc = lt_config_load(path, &config);
    if (rc != 0) {
        return rc;
    }
    if (lt_config_get_string(config, "server", "host", &value) == 0 ||
        lt_config_get_string(config, "server", "bind", &value) == 0) {
        (void)snprintf(server->host, sizeof(server->host), "%s", value);
    }
    if (lt_config_get_int(config, "server", "http_port", &ivalue) == 0 && ivalue > 0 && ivalue <= 65535) {
        server->http_port = (uint16_t)ivalue;
    }
    if (lt_config_get_int(config, "server", "telnet_port", &ivalue) == 0 && ivalue > 0 && ivalue <= 65535) {
        server->telnet_port = (uint16_t)ivalue;
    }
    if (lt_config_get_string(config, "server", "token", &value) == 0) {
        (void)cg_manager_set_token(&server->manager, value);
    }
    memset(&profile, 0, sizeof(profile));
    if (lt_config_get_string(config, "profile", "name", &value) == 0) {
        (void)snprintf(profile.name, sizeof(profile.name), "%s", value);
        if (lt_config_get_string(config, "profile", "host", &value) == 0) {
            (void)snprintf(profile.host, sizeof(profile.host), "%s", value);
        }
        if (lt_config_get_int(config, "profile", "port", &ivalue) == 0 && ivalue > 0 && ivalue <= 65535) {
            profile.port = (uint16_t)ivalue;
        }
        if (lt_config_get_string(config, "profile", "prompt_regex", &value) == 0) {
            (void)snprintf(profile.prompt_regex, sizeof(profile.prompt_regex), "%s", value);
        }
        profile.connect_timeout_ms = 5000;
        profile.auto_reconnect = true;
        (void)cg_manager_add_profile(&server->manager, &profile);
    }
    lt_config_free(config);
    return 0;
}

static int cg_server_start(cg_server_t *server)
{
    int rc;

    rc = lt_loop_new(&server->loop);
    if (rc != 0) {
        return rc;
    }
    rc = lt_tcp_listen(server->host, server->http_port, 128, &server->http_fd);
    if (rc != 0) {
        lt_log_error("HTTP listen failed on %s:%u: %s", server->host, (unsigned)server->http_port, lt_strerror(rc));
        return rc;
    }
    rc = lt_tcp_listen(server->host, server->telnet_port, 128, &server->telnet_fd);
    if (rc != 0) {
        lt_log_error("Telnet listen failed on %s:%u: %s", server->host, (unsigned)server->telnet_port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->http_fd, LT_FD_READABLE, cg_http_accept_cb, server, &server->http_watch);
    rc = rc != 0 ? rc : lt_fd_watch(server->loop, server->telnet_fd, LT_FD_READABLE,
                                    cg_telnet_accept_cb, server, &server->telnet_watch);
    rc = rc != 0 ? rc : lt_timer_new(server->loop, 50u, 50u, cg_tick_cb, server, &server->tick_timer);
    if (rc != 0) {
        return rc;
    }
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    lt_log_info("cligw HTTP listening on http://%s:%u", server->host, (unsigned)server->http_port);
    lt_log_info("cligw Telnet gateway listening on %s:%u", server->host, (unsigned)server->telnet_port);
    if (server->manager.token_enabled) {
        printf("cligw token: %s\n", server->manager.token);
        fflush(stdout);
    }
    return lt_loop_run(server->loop);
}

static void cg_server_cleanup(cg_server_t *server)
{
    while (server->clients != NULL) {
        cg_client_destroy(server->clients);
    }
    cg_manager_close(&server->manager);
    lt_timer_free(server->tick_timer);
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->http_watch);
    lt_fd_free(server->telnet_watch);
    if (server->http_fd >= 0) {
        close(server->http_fd);
    }
    if (server->telnet_fd >= 0) {
        close(server->telnet_fd);
    }
    lt_loop_free(server->loop);
}

static int cg_cmd_serve(int argc, char **argv)
{
    cg_server_t server;
    const char *config_path = NULL;
    const char *token = "off";
    const char *prompt = "[#>$] *$";
    const char *profile_specs[CG_MAX_PROFILES];
    size_t profile_spec_count = 0u;
    int i;
    int rc;

    memset(&server, 0, sizeof(server));
    server.http_fd = -1;
    server.telnet_fd = -1;
    (void)snprintf(server.host, sizeof(server.host), "%s", "127.0.0.1");
    server.http_port = 8084u;
    server.telnet_port = 2323u;
    cg_manager_init(&server.manager, token);

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = cg_arg_value(argc, argv, &i, "--config")) != NULL) {
            config_path = value;
        } else if ((value = cg_arg_value(argc, argv, &i, "--bind")) != NULL) {
            (void)snprintf(server.host, sizeof(server.host), "%s", value);
        } else if ((value = cg_arg_value(argc, argv, &i, "--http-port")) != NULL ||
                   (value = cg_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (cg_parse_u16_text(value, &server.http_port) != 0) {
                return 1;
            }
        } else if ((value = cg_arg_value(argc, argv, &i, "--telnet-port")) != NULL) {
            if (cg_parse_u16_text(value, &server.telnet_port) != 0) {
                return 1;
            }
        } else if ((value = cg_arg_value(argc, argv, &i, "--token")) != NULL) {
            token = value;
            (void)cg_manager_set_token(&server.manager, token);
        } else if ((value = cg_arg_value(argc, argv, &i, "--prompt")) != NULL) {
            prompt = value;
        } else if ((value = cg_arg_value(argc, argv, &i, "--profile")) != NULL) {
            if (profile_spec_count >= CG_MAX_PROFILES) {
                return 1;
            }
            profile_specs[profile_spec_count++] = value;
        } else {
            cg_usage(stderr, argv[0]);
            return 1;
        }
    }
    if (config_path != NULL && cg_server_load_config(&server, config_path) != 0) {
        fprintf(stderr, "failed to load config: %s\n", config_path);
        return 1;
    }
    for (i = 0; i < (int)profile_spec_count; i++) {
        rc = cg_manager_add_profile_spec(&server.manager, profile_specs[i], prompt);
        if (rc != 0 && rc != -EEXIST) {
            fprintf(stderr, "bad profile: %s\n", profile_specs[i]);
            return 1;
        }
    }
    rc = cg_server_start(&server);
    cg_server_cleanup(&server);
    return rc == 0 ? 0 : 1;
}

static int cg_parse_url(const char *url, cg_url_t *out)
{
    const char *p;
    const char *host_start;
    const char *path_start;
    size_t host_len;

    if (url == NULL || out == NULL || strncmp(url, "http://", 7u) != 0) {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    out->port = 80u;
    host_start = url + 7u;
    p = host_start;
    while (*p != '\0' && *p != ':' && *p != '/') {
        p++;
    }
    host_len = (size_t)(p - host_start);
    if (host_len == 0u || host_len >= sizeof(out->host)) {
        return -EINVAL;
    }
    memcpy(out->host, host_start, host_len);
    out->host[host_len] = '\0';
    if (*p == ':') {
        const char *port_start = ++p;
        char port_text[16];
        size_t port_len;
        while (*p >= '0' && *p <= '9') {
            p++;
        }
        port_len = (size_t)(p - port_start);
        if (port_len == 0u || port_len >= sizeof(port_text)) {
            return -EINVAL;
        }
        memcpy(port_text, port_start, port_len);
        port_text[port_len] = '\0';
        if (cg_parse_u16_text(port_text, &out->port) != 0) {
            return -EINVAL;
        }
    }
    path_start = *p == '/' ? p : "/";
    if (snprintf(out->path, sizeof(out->path), "%s", path_start) >= (int)sizeof(out->path)) {
        return -ENAMETOOLONG;
    }
    return 0;
}

static int cg_write_all(int fd, const void *data, size_t len)
{
    const unsigned char *bytes = (const unsigned char *)data;
    size_t written = 0u;

    while (written < len) {
        ssize_t n = write(fd, bytes + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (n == 0) {
            return -EPIPE;
        }
        written += (size_t)n;
    }
    return 0;
}

static int cg_http_status_to_error(int status)
{
    if (status >= 200 && status < 300) {
        return 0;
    }
    return status == 403 ? -EACCES : status == 404 ? -ENOENT : -EIO;
}

static int cg_http_request_raw(const cg_url_t *url, const char *method, const char *token,
                               const char *body, lt_buf_t **out_body)
{
    int fd = -1;
    lt_buf_t *request = NULL;
    lt_buf_t *response = NULL;
    char buf[8192];
    int rc;

    rc = lt_tcp_connect(url->host, url->port, false, &fd);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_new(1024u, &request);
    rc = rc != 0 ? rc : lt_buf_new(8192u, &response);
    if (rc != 0) {
        close(fd);
        lt_buf_free(request);
        return rc;
    }
    rc = lt_buf_appendf(request,
                        "%s %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n",
                        method, url->path, url->host, body == NULL ? 0u : strlen(body));
    if (token != NULL) {
        rc = rc != 0 ? rc : lt_buf_appendf(request, "X-Cligw-Token: %s\r\n", token);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(request, "\r\n");
    rc = rc != 0 ? rc : lt_buf_append_cstr(request, body == NULL ? "" : body);
    if (rc == 0) {
        rc = cg_write_all(fd, lt_buf_data(request), lt_buf_size(request));
    }
    if (rc != 0) {
        close(fd);
        lt_buf_free(request);
        lt_buf_free(response);
        return rc;
    }
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            rc = -errno;
            break;
        }
        if (n == 0) {
            rc = 0;
            break;
        }
        rc = lt_buf_append(response, buf, (size_t)n);
        if (rc != 0) {
            break;
        }
    }
    close(fd);
    lt_buf_free(request);
    if (rc == 0) {
        int status = 0;
        const char *head_end = strstr(lt_buf_data(response), "\r\n\r\n");
        if (sscanf(lt_buf_data(response), "HTTP/%*s %d", &status) != 1 || head_end == NULL) {
            rc = -EIO;
        } else {
            rc = cg_http_status_to_error(status);
            if (rc == 0 && out_body != NULL) {
                lt_buf_t *body_buf = NULL;
                size_t off = (size_t)(head_end + 4u - lt_buf_data(response));
                if (lt_buf_new(1024u, &body_buf) == 0) {
                    (void)lt_buf_append(body_buf, lt_buf_data(response) + off, lt_buf_size(response) - off);
                    *out_body = body_buf;
                }
            }
        }
    }
    lt_buf_free(response);
    return rc;
}

static int cg_cmd_sessions(int argc, char **argv)
{
    cg_url_t url;
    const char *server_url = NULL;
    const char *token = NULL;
    lt_buf_t *body = NULL;
    int i;

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = cg_arg_value(argc, argv, &i, "--server")) != NULL) {
            server_url = value;
        } else if ((value = cg_arg_value(argc, argv, &i, "--token")) != NULL) {
            token = value;
        } else {
            cg_usage(stderr, argv[0]);
            return 1;
        }
    }
    if (server_url == NULL || cg_parse_url(server_url, &url) != 0) {
        cg_usage(stderr, argv[0]);
        return 1;
    }
    (void)snprintf(url.path, sizeof(url.path), "%s", "/api/sessions");
    if (cg_http_request_raw(&url, "GET", token, NULL, &body) != 0 || body == NULL) {
        fprintf(stderr, "sessions failed\n");
        lt_buf_free(body);
        return 1;
    }
    fputs(lt_buf_data(body), stdout);
    lt_buf_free(body);
    return 0;
}

static int cg_cmd_expect(int argc, char **argv)
{
    cg_url_t url;
    const char *server_url = NULL;
    const char *token = NULL;
    const char *session = NULL;
    const char *send = "";
    const char *expect = NULL;
    int64_t timeout = 3000;
    lt_buf_t *json = NULL;
    lt_buf_t *body = NULL;
    int i;
    int rc;

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = cg_arg_value(argc, argv, &i, "--server")) != NULL) {
            server_url = value;
        } else if ((value = cg_arg_value(argc, argv, &i, "--token")) != NULL) {
            token = value;
        } else if ((value = cg_arg_value(argc, argv, &i, "--session")) != NULL) {
            session = value;
        } else if ((value = cg_arg_value(argc, argv, &i, "--send")) != NULL) {
            send = value;
        } else if ((value = cg_arg_value(argc, argv, &i, "--expect")) != NULL) {
            expect = value;
        } else if ((value = cg_arg_value(argc, argv, &i, "--timeout")) != NULL) {
            timeout = strtoll(value, NULL, 10);
        } else {
            cg_usage(stderr, argv[0]);
            return 1;
        }
    }
    if (server_url == NULL || session == NULL || expect == NULL || cg_parse_url(server_url, &url) != 0) {
        cg_usage(stderr, argv[0]);
        return 1;
    }
    if (snprintf(url.path, sizeof(url.path), "/api/sessions/%s/expect", session) >= (int)sizeof(url.path)) {
        return 1;
    }
    rc = lt_buf_new(512u, &json);
    if (rc != 0) {
        return 1;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "send", send, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "expect", expect, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "timeout_ms", timeout, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = cg_http_request_raw(&url, "POST", token, lt_buf_data(json), &body);
    }
    lt_buf_free(json);
    if (rc != 0 || body == NULL) {
        fprintf(stderr, "expect failed\n");
        lt_buf_free(body);
        return 1;
    }
    fputs(lt_buf_data(body), stdout);
    lt_buf_free(body);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        cg_usage(stderr, argv[0]);
        return 1;
    }
    if (strcmp(argv[1], "serve") == 0) {
        return cg_cmd_serve(argc, argv);
    }
    if (strcmp(argv[1], "sessions") == 0) {
        return cg_cmd_sessions(argc, argv);
    }
    if (strcmp(argv[1], "expect") == 0) {
        return cg_cmd_expect(argc, argv);
    }
    cg_usage(stderr, argv[0]);
    return 1;
}
