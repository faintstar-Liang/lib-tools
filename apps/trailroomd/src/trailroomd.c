#include "tr_core.h"

#include <tools/tools.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef TR_WEB_ROOT
#define TR_WEB_ROOT "apps/trailroomd/web"
#endif

#define TR_MAX_CLIENTS 160
#define TR_READ_LIMIT (128u * 1024u)
#define TR_OUT_LIMIT (1024u * 1024u)

typedef struct tr_client tr_client_t;

typedef struct tr_server {
    lt_loop_t *loop;
    int listen_fd;
    lt_fd_t *listen_watch;
    lt_timer_t *sim_timer;
    lt_timer_t *ttl_timer;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    lt_tick_t sim_tick;
    lt_tick_t snapshot_tick;
    lt_rate_t create_rate;
    tr_manager_t manager;
    tr_client_t *clients;
    size_t client_count;
    char host[64];
    uint16_t port;
    int64_t room_ttl_ms;
} tr_server_t;

struct tr_client {
    tr_server_t *server;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    lt_rate_t input_rate;
    bool websocket;
    bool close_after_write;
    char room_id[TR_ROOM_ID_LEN];
    char token[TR_TOKEN_LEN];
    tr_client_t *next;
};

static void tr_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s serve [--bind HOST] [--port N] [--room-ttl SECONDS]\n"
            "  %s --help\n",
            program, program);
}

static const char *tr_arg_value(int argc, char **argv, int *index, const char *name)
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

static int tr_parse_u16(const char *text, uint16_t *out)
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

static void tr_client_refresh(tr_client_t *client)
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

static void tr_client_destroy(tr_client_t *client)
{
    tr_client_t **cursor;
    tr_server_t *server;

    if (client == NULL) {
        return;
    }
    server = client->server;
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
    lt_buf_free(client->in);
    lt_buf_free(client->out);
    free(client);
}

static int tr_send_error(tr_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static int tr_send_json(tr_client_t *client, int status, lt_buf_t *json)
{
    int rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8",
                                          (uint64_t)lt_buf_size(json), NULL);

    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static int tr_read_file_all(const char *path, lt_buf_t *out)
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

static int tr_send_static(tr_client_t *client, const lt_http_request_t *request)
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
        lt_path_join_under_root(TR_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return tr_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(4096u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = tr_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return tr_send_error(client, 404, "file not found");
    }
    rc = lt_http_append_response_head(client->out, 200, lt_path_mime_type(path),
                                      (uint64_t)lt_buf_size(body), NULL);
    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    lt_buf_free(body);
    return rc;
}

static int tr_append_room_event(tr_room_t *room, const char *viewer_token,
                                const char *event, lt_buf_t *out)
{
    int rc;

    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "event", event, false);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"room\":");
    rc = rc != 0 ? rc : tr_room_snapshot_json(room, viewer_token, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static void tr_ws_send_room(tr_client_t *client, tr_room_t *room, const char *event)
{
    lt_buf_t *json = NULL;

    if (client == NULL || room == NULL || lt_buf_size(client->out) > TR_OUT_LIMIT / 2u) {
        return;
    }
    if (lt_buf_new(8192u, &json) != 0) {
        return;
    }
    if (tr_append_room_event(room, client->token, event, json) == 0) {
        (void)lt_ws_append_text(client->out, lt_buf_data(json));
        tr_client_refresh(client);
    }
    lt_buf_free(json);
}

static void tr_broadcast_room(tr_server_t *server, tr_room_t *room, const char *event)
{
    tr_client_t *client;

    if (server == NULL || room == NULL) {
        return;
    }
    for (client = server->clients; client != NULL; client = client->next) {
        if (client->websocket && strcmp(client->room_id, room->id) == 0) {
            tr_ws_send_room(client, room, event);
        }
    }
}

static int tr_send_health(tr_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc;

    rc = lt_buf_new(512u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "name", "trailroomd", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "version", TR_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "rooms", (int64_t)client->server->manager.room_count, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"capabilities\":[\"trail-arena\",\"rooms\",\"websocket\",\"spectator\"]}");
    if (rc == 0) {
        rc = tr_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int tr_handle_create_room(tr_client_t *client, const char *body)
{
    char name[TR_MAX_NAME] = "Trail Room";
    tr_room_t *room = NULL;
    lt_buf_t *json = NULL;
    int64_t now = lt_time_monotonic_ms();
    int rc;

    if (lt_rate_allow(&client->server->create_rate, 1.0, now) != 0) {
        return tr_send_error(client, 429, "rate limited");
    }
    (void)lt_json_get_string(body, "name", name, sizeof(name));
    rc = tr_room_create(&client->server->manager, name, &room);
    if (rc != 0) {
        return tr_send_error(client, rc == -ENOSPC ? 500 : 400, lt_strerror(rc));
    }
    rc = lt_buf_new(8192u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "room_id", room->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "join_token", room->join_token, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "session_token", room->players[0].participant.token, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "player_id", "p1", true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"room\":");
    rc = rc != 0 ? rc : tr_room_snapshot_json(room, room->players[0].participant.token, json);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = tr_send_json(client, 201, json);
    }
    lt_buf_free(json);
    return rc;
}

static int tr_handle_join_room(tr_client_t *client, const char *room_id, const char *body)
{
    tr_room_t *room = tr_room_find(&client->server->manager, room_id);
    char join_token[TR_TOKEN_LEN] = "";
    char name[TR_MAX_NAME] = "";
    char session_token[TR_TOKEN_LEN];
    tr_role_t role = TR_ROLE_NONE;
    int player_index = -1;
    lt_buf_t *json = NULL;
    int rc;

    if (room == NULL) {
        return tr_send_error(client, 404, "room not found");
    }
    (void)lt_json_get_string(body, "join_token", join_token, sizeof(join_token));
    (void)lt_json_get_string(body, "token", join_token, sizeof(join_token));
    (void)lt_json_get_string(body, "name", name, sizeof(name));
    rc = tr_room_join(room, join_token, name, session_token, &role, &player_index);
    if (rc != 0) {
        return tr_send_error(client, rc == -EACCES ? 403 : 400, lt_strerror(rc));
    }
    tr_broadcast_room(client->server, room, "player_changed");
    rc = lt_buf_new(8192u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "room_id", room->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "session_token", session_token, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "role", tr_role_name(role), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "player_id", tr_player_id(player_index), true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"room\":");
    rc = rc != 0 ? rc : tr_room_snapshot_json(room, session_token, json);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = tr_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int tr_handle_room_get(tr_client_t *client, const lt_http_request_t *request, const char *room_id)
{
    tr_room_t *room = tr_room_find(&client->server->manager, room_id);
    char token[TR_TOKEN_LEN] = "";
    lt_buf_t *json = NULL;
    int rc;

    if (room == NULL) {
        return tr_send_error(client, 404, "room not found");
    }
    if (lt_http_query_get(request->query, "token", token, sizeof(token)) != 0 ||
        !tr_room_token_valid(room, token)) {
        return tr_send_error(client, 403, "room token rejected");
    }
    rc = lt_buf_new(8192u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = tr_room_snapshot_json(room, token, json);
    if (rc == 0) {
        rc = tr_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int tr_upgrade_ws(tr_client_t *client, const lt_http_request_t *request)
{
    const char *key = lt_http_get_header(request, "Sec-WebSocket-Key");
    const char *room_id = request->path + strlen("/ws/rooms/");
    char token[TR_TOKEN_LEN] = "";
    tr_room_t *room;
    tr_role_t role;

    if (key == NULL || lt_http_query_get(request->query, "token", token, sizeof(token)) != 0) {
        return tr_send_error(client, 400, "missing websocket token");
    }
    room = tr_room_find(&client->server->manager, room_id);
    role = tr_room_role_for_token(room, token);
    if (room == NULL || role == TR_ROLE_NONE || strcmp(token, room->join_token) == 0) {
        return tr_send_error(client, 403, "session token rejected");
    }
    client->websocket = true;
    client->close_after_write = false;
    (void)snprintf(client->room_id, sizeof(client->room_id), "%s", room->id);
    (void)snprintf(client->token, sizeof(client->token), "%s", token);
    if (lt_ws_append_handshake_response(client->out, key) != 0) {
        return -ENOMEM;
    }
    tr_ws_send_room(client, room, "room_snapshot");
    return 0;
}

static int tr_handle_request(tr_client_t *client, const lt_http_request_t *request, const char *body)
{
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return tr_send_health(client);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/rooms") == 0) {
        return tr_handle_create_room(client, body);
    }
    if (strncmp(request->path, "/api/rooms/", 11u) == 0) {
        const char *rest = request->path + 11u;
        const char *slash = strchr(rest, '/');
        char room_id[TR_ROOM_ID_LEN];
        size_t room_len = slash == NULL ? strlen(rest) : (size_t)(slash - rest);

        if (room_len == 0u || room_len >= sizeof(room_id)) {
            return tr_send_error(client, 400, "bad room id");
        }
        memcpy(room_id, rest, room_len);
        room_id[room_len] = '\0';
        if (strcmp(request->method, "GET") == 0 && slash == NULL) {
            return tr_handle_room_get(client, request, room_id);
        }
        if (strcmp(request->method, "POST") == 0 && slash != NULL && strcmp(slash + 1, "join") == 0) {
            return tr_handle_join_room(client, room_id, body);
        }
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/ws/rooms/", 10u) == 0) {
        return tr_upgrade_ws(client, request);
    }
    if (strcmp(request->method, "GET") == 0) {
        return tr_send_static(client, request);
    }
    return tr_send_error(client, 405, "method not allowed");
}

static void tr_ws_send_error(tr_client_t *client, const char *message)
{
    lt_buf_t *json = NULL;

    if (lt_buf_new(256u, &json) != 0) {
        return;
    }
    if (lt_buf_append_cstr(json, "{") == 0 &&
        lt_json_append_key_string(json, "event", "error", false) == 0 &&
        lt_json_append_key_string(json, "message", message == NULL ? "error" : message, true) == 0 &&
        lt_buf_append_cstr(json, "}") == 0) {
        (void)lt_ws_append_text(client->out, lt_buf_data(json));
    }
    lt_buf_free(json);
}

static void tr_send_pong(tr_client_t *client)
{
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

static void tr_handle_ws_text(tr_client_t *client, const char *text)
{
    char event[64] = "";
    tr_room_t *room = tr_room_find(&client->server->manager, client->room_id);

    if (room == NULL || lt_json_get_string(text, "event", event, sizeof(event)) != 0) {
        return;
    }
    if (strcmp(event, "hello") == 0) {
        tr_ws_send_room(client, room, "room_snapshot");
    } else if (strcmp(event, "ready") == 0) {
        bool ready = true;
        tr_step_result_t result;
        int rc;

        (void)lt_json_get_bool(text, "ready", &ready);
        rc = tr_room_set_ready(room, client->token, ready, lt_time_wall_ms(), &result);
        if (rc != 0) {
            tr_ws_send_error(client, lt_strerror(rc));
            return;
        }
        tr_broadcast_room(client->server, room, result.round_started ? "round_started" : "player_changed");
    } else if (strcmp(event, "input") == 0) {
        int64_t turn = 0;
        int rc;

        if (lt_rate_allow(&client->input_rate, 1.0, lt_time_monotonic_ms()) != 0) {
            return;
        }
        if (lt_json_get_int64(text, "turn", &turn) != 0) {
            tr_ws_send_error(client, "bad input");
            return;
        }
        rc = tr_room_set_input(room, client->token, (int)turn);
        if (rc != 0) {
            tr_ws_send_error(client, lt_strerror(rc));
        }
    } else if (strcmp(event, "set_name") == 0) {
        char name[TR_MAX_NAME] = "";
        int rc;

        if (lt_json_get_string(text, "name", name, sizeof(name)) != 0) {
            tr_ws_send_error(client, "bad name");
            return;
        }
        rc = tr_room_set_name(room, client->token, name);
        if (rc != 0) {
            tr_ws_send_error(client, lt_strerror(rc));
            return;
        }
        tr_broadcast_room(client->server, room, "player_changed");
    } else if (strcmp(event, "ping") == 0) {
        tr_send_pong(client);
    }
}

static int tr_process_ws(tr_client_t *client)
{
    while (lt_buf_size(client->in) > 0u) {
        lt_ws_frame_t frame;
        size_t consumed = 0u;
        char payload[8192];
        int rc = lt_ws_parse_frame((const unsigned char *)lt_buf_data(client->in), lt_buf_size(client->in),
                                   &frame, &consumed);
        if (rc == -EAGAIN) {
            return 0;
        }
        if (rc != 0 || frame.payload_len >= sizeof(payload)) {
            return -EINVAL;
        }
        if (frame.opcode == LT_WS_TEXT) {
            rc = lt_ws_unmask_payload(&frame, (const unsigned char *)lt_buf_data(client->in), payload, sizeof(payload));
            if (rc == 0) {
                tr_handle_ws_text(client, payload);
            }
        } else if (frame.opcode == LT_WS_PING) {
            rc = lt_ws_unmask_payload(&frame, (const unsigned char *)lt_buf_data(client->in), payload, sizeof(payload));
            if (rc == 0) {
                (void)lt_ws_append_pong(client->out, payload, (size_t)frame.payload_len);
            }
        } else if (frame.opcode == LT_WS_CLOSE) {
            (void)lt_ws_append_close(client->out, 1000u, "bye");
            client->close_after_write = true;
        }
        (void)lt_buf_consume(client->in, consumed);
    }
    return 0;
}

static int tr_process_http(tr_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    const char *body;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in), &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return tr_send_error(client, 400, "bad request");
    }
    body = lt_buf_data(client->in) + request.body_offset;
    rc = tr_handle_request(client, &request, body);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static void tr_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    tr_client_t *client = (tr_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        tr_client_destroy(client);
        return;
    }
    if ((events & LT_FD_READABLE) != 0u) {
        for (;;) {
            ssize_t n = read(fd, buf, sizeof(buf));
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                if (errno == EINTR) {
                    continue;
                }
                tr_client_destroy(client);
                return;
            }
            if (n == 0) {
                tr_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > TR_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                tr_client_destroy(client);
                return;
            }
        }
        if (client->websocket) {
            if (tr_process_ws(client) != 0) {
                tr_client_destroy(client);
                return;
            }
        } else if (tr_process_http(client) != 0) {
            tr_client_destroy(client);
            return;
        }
    }
    if ((events & LT_FD_WRITABLE) != 0u) {
        while (lt_buf_size(client->out) > 0u) {
            ssize_t n = write(fd, lt_buf_data(client->out), lt_buf_size(client->out));
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                if (errno == EINTR) {
                    continue;
                }
                tr_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && client->close_after_write) {
            tr_client_destroy(client);
            return;
        }
    }
    if (lt_buf_size(client->out) > TR_OUT_LIMIT) {
        tr_client_destroy(client);
        return;
    }
    tr_client_refresh(client);
}

static void tr_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    tr_server_t *server = (tr_server_t *)user_data;

    (void)loop;
    (void)watch;
    (void)events;
    for (;;) {
        tr_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= TR_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (tr_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->fd = client_fd;
        (void)lt_rate_init(&client->input_rate, 20.0, 20.0, lt_time_monotonic_ms());
        if (lt_buf_new(4096u, &client->in) != 0 ||
            lt_buf_new(4096u, &client->out) != 0 ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, tr_client_cb, client, &client->watch) != 0) {
            tr_client_destroy(client);
            continue;
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
    }
}

static size_t tr_room_ws_count(const tr_server_t *server, const char *room_id)
{
    const tr_client_t *client;
    size_t count = 0u;

    for (client = server->clients; client != NULL; client = client->next) {
        if (client->websocket && strcmp(client->room_id, room_id) == 0) {
            count++;
        }
    }
    return count;
}

static void tr_ttl_cb(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    tr_server_t *server = (tr_server_t *)user_data;
    int64_t now = lt_time_wall_ms();
    size_t i = 0u;

    (void)loop;
    (void)timer;
    if (server == NULL || server->room_ttl_ms <= 0) {
        return;
    }
    while (i < server->manager.room_count) {
        tr_room_t *room = &server->manager.rooms[i];
        if (tr_room_ws_count(server, room->id) == 0u) {
            if (room->last_empty_ms == 0) {
                room->last_empty_ms = now;
            } else if (now - room->last_empty_ms >= server->room_ttl_ms) {
                if (i + 1u < server->manager.room_count) {
                    memmove(&server->manager.rooms[i], &server->manager.rooms[i + 1u],
                            (server->manager.room_count - i - 1u) * sizeof(server->manager.rooms[i]));
                }
                server->manager.room_count--;
                memset(&server->manager.rooms[server->manager.room_count], 0,
                       sizeof(server->manager.rooms[server->manager.room_count]));
                continue;
            }
        } else {
            room->last_empty_ms = 0;
        }
        i++;
    }
}

static void tr_sim_cb(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    tr_server_t *server = (tr_server_t *)user_data;
    int64_t mono = lt_time_monotonic_ms();
    int64_t wall = lt_time_wall_ms();
    uint32_t sim_steps;
    uint32_t snap_steps;
    uint32_t i;

    (void)loop;
    (void)timer;
    sim_steps = lt_tick_poll(&server->sim_tick, mono);
    for (i = 0u; i < sim_steps; i++) {
        size_t r;
        for (r = 0u; r < server->manager.room_count; r++) {
            tr_room_t *room = &server->manager.rooms[r];
            tr_step_result_t result;
            if (tr_room_step(room, wall, lt_tick_interval_ms(&server->sim_tick), &result) == 0 &&
                result.round_ended) {
                tr_broadcast_room(server, room, result.game_finished ? "game_finished" : "round_ended");
            }
        }
    }
    snap_steps = lt_tick_poll(&server->snapshot_tick, mono);
    if (snap_steps > 0u) {
        size_t r;
        for (r = 0u; r < server->manager.room_count; r++) {
            tr_room_t *room = &server->manager.rooms[r];
            if (room->state == TR_ROOM_PLAYING && tr_room_ws_count(server, room->id) > 0u) {
                tr_broadcast_room(server, room, "game_snapshot");
            }
        }
    }
}

static int tr_server_start(tr_server_t *server)
{
    int64_t now = lt_time_monotonic_ms();
    int rc;

    rc = lt_loop_new(&server->loop);
    if (rc != 0) {
        return rc;
    }
    rc = lt_tcp_listen(server->host, server->port, 128, &server->listen_fd);
    if (rc != 0) {
        lt_log_error("trailroomd listen failed on %s:%u: %s", server->host, (unsigned)server->port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->listen_fd, LT_FD_READABLE, tr_accept_cb, server, &server->listen_watch);
    rc = rc != 0 ? rc : lt_tick_init(&server->sim_tick, TR_SIM_HZ, 5u, now);
    rc = rc != 0 ? rc : lt_tick_init(&server->snapshot_tick, TR_SNAPSHOT_HZ, 2u, now);
    rc = rc != 0 ? rc : lt_rate_init(&server->create_rate, 8.0, 1.0, now);
    rc = rc != 0 ? rc : lt_timer_new(server->loop, 10u, 10u, tr_sim_cb, server, &server->sim_timer);
    rc = rc != 0 ? rc : lt_timer_new(server->loop, 10000u, 10000u, tr_ttl_cb, server, &server->ttl_timer);
    if (rc != 0) {
        return rc;
    }
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    lt_log_info("trailroomd listening on http://%s:%u", server->host, (unsigned)server->port);
    return lt_loop_run(server->loop);
}

static void tr_server_cleanup(tr_server_t *server)
{
    while (server->clients != NULL) {
        tr_client_destroy(server->clients);
    }
    lt_timer_free(server->sim_timer);
    lt_timer_free(server->ttl_timer);
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->listen_watch);
    if (server->listen_fd >= 0) {
        close(server->listen_fd);
    }
    lt_loop_free(server->loop);
}

int main(int argc, char **argv)
{
    tr_server_t server;
    int i;
    bool help = false;

    memset(&server, 0, sizeof(server));
    server.listen_fd = -1;
    (void)snprintf(server.host, sizeof(server.host), "%s", "127.0.0.1");
    server.port = 8086u;
    server.room_ttl_ms = 3600LL * 1000LL;
    tr_manager_init(&server.manager);

    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        tr_usage(stdout, argv[0]);
        return 0;
    }
    if (argc < 2 || strcmp(argv[1], "serve") != 0) {
        tr_usage(stderr, argv[0]);
        return 1;
    }
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = tr_arg_value(argc, argv, &i, "--bind")) != NULL) {
            (void)snprintf(server.host, sizeof(server.host), "%s", value);
        } else if ((value = tr_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (tr_parse_u16(value, &server.port) != 0) {
                return 1;
            }
        } else if ((value = tr_arg_value(argc, argv, &i, "--room-ttl")) != NULL) {
            char *end = NULL;
            long ttl = strtol(value, &end, 10);
            if (end == value || *end != '\0' || ttl < 0) {
                return 1;
            }
            server.room_ttl_ms = (int64_t)ttl * 1000LL;
        } else if (strcmp(argv[i], "--help") == 0) {
            help = true;
        } else {
            tr_usage(stderr, argv[0]);
            return 1;
        }
    }
    if (help) {
        tr_usage(stdout, argv[0]);
        return 0;
    }
    {
        int rc = tr_server_start(&server);
        tr_server_cleanup(&server);
        return rc == 0 ? 0 : 1;
    }
}
