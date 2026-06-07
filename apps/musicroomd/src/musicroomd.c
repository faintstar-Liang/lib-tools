#include "mr_core.h"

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

#ifndef MR_WEB_ROOT
#define MR_WEB_ROOT "apps/musicroomd/web"
#endif

#define MR_MAX_CLIENTS 128
#define MR_READ_LIMIT (128u * 1024u)

typedef struct mr_client mr_client_t;

typedef struct mr_server {
    lt_loop_t *loop;
    int listen_fd;
    lt_fd_t *listen_watch;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    mr_library_t library;
    mr_room_manager_t rooms;
    mr_client_t *clients;
    size_t client_count;
    char host[64];
    uint16_t port;
} mr_server_t;

struct mr_client {
    mr_server_t *server;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    int file_fd;
    uint64_t file_remaining;
    bool websocket;
    bool close_after_write;
    char room_id[16];
    char token[MR_TOKEN_LEN];
    char session_id[MR_TOKEN_LEN];
    mr_client_t *next;
};

static int mr_send_json(mr_client_t *client, int status, lt_buf_t *json)
{
    int rc;
    uint64_t len = (uint64_t)lt_buf_size(json);

    rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8", len, NULL);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static int mr_send_error(mr_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static void mr_client_refresh_events(mr_client_t *client)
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

static void mr_client_destroy(mr_client_t *client)
{
    mr_client_t **cursor;
    mr_server_t *server;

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
    if (client->file_fd >= 0) {
        close(client->file_fd);
    }
    lt_buf_free(client->in);
    lt_buf_free(client->out);
    free(client);
}

static int mr_append_room_event(mr_room_t *room, const mr_library_t *library, lt_buf_t *out, const char *event)
{
    int rc;

    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "event", event, false);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"room\":");
    rc = rc != 0 ? rc : mr_room_snapshot_json(room, library, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static void mr_broadcast_room(mr_server_t *server, mr_room_t *room, const char *event)
{
    mr_client_t *client;
    lt_buf_t *message = NULL;

    if (lt_buf_new(1024u, &message) != 0) {
        return;
    }
    if (mr_append_room_event(room, &server->library, message, event) != 0) {
        lt_buf_free(message);
        return;
    }
    for (client = server->clients; client != NULL; client = client->next) {
        if (client->websocket && strcmp(client->room_id, room->id) == 0) {
            (void)lt_ws_append_text(client->out, lt_buf_data(message));
            mr_client_refresh_events(client);
        }
    }
    lt_buf_free(message);
}

static int mr_send_file_response(mr_client_t *client, const char *path, const lt_http_request_t *request)
{
    struct stat st;
    int fd;
    lt_http_range_t range;
    const char *range_header;
    uint64_t start = 0u;
    uint64_t length;
    int status = 200;
    char extra[256] = "";
    int rc;

    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return mr_send_error(client, 404, "file not found");
    }
    range_header = lt_http_get_header(request, "Range");
    rc = lt_http_parse_range(range_header, (uint64_t)st.st_size, &range);
    if (rc == -ERANGE) {
        (void)snprintf(extra, sizeof(extra), "Content-Range: bytes */%llu\r\n",
                       (unsigned long long)st.st_size);
        client->close_after_write = true;
        return lt_http_append_response_head(client->out, 416, "text/plain", 0u, extra);
    }
    if (rc != 0) {
        return mr_send_error(client, 400, "invalid range");
    }
    if (range.present) {
        status = 206;
        start = range.start;
        length = range.length;
        (void)snprintf(extra, sizeof(extra),
                       "Accept-Ranges: bytes\r\nContent-Range: bytes %llu-%llu/%llu\r\n",
                       (unsigned long long)range.start, (unsigned long long)range.end,
                       (unsigned long long)st.st_size);
    } else {
        length = (uint64_t)st.st_size;
        (void)snprintf(extra, sizeof(extra), "Accept-Ranges: bytes\r\n");
    }

    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return mr_send_error(client, 404, "file not found");
    }
    if (lseek(fd, (off_t)start, SEEK_SET) < 0) {
        close(fd);
        return mr_send_error(client, 500, "seek failed");
    }
    rc = lt_http_append_response_head(client->out, status, lt_path_mime_type(path), length, extra);
    if (rc != 0) {
        close(fd);
        return rc;
    }
    client->file_fd = fd;
    client->file_remaining = length;
    client->close_after_write = true;
    return 0;
}

static int mr_send_static(mr_client_t *client, const lt_http_request_t *request)
{
    char relative[1024];
    char path[1400];
    const char *url_path = request->path;

    if (strcmp(url_path, "/") == 0) {
        url_path = "/index.html";
    }
    if (url_path[0] == '/') {
        url_path++;
    }
    if (lt_path_normalize_relative(url_path, relative, sizeof(relative)) != 0) {
        return mr_send_error(client, 403, "invalid path");
    }
    if (lt_path_join_under_root(MR_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return mr_send_error(client, 403, "invalid path");
    }
    return mr_send_file_response(client, path, request);
}

static int mr_send_health(mr_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc;

    rc = lt_buf_new(512u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "name", "musicroomd", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "version", "0.1.0", true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "track_count",
                                               (int64_t)client->server->library.track_count, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "sqlite_enabled", false, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"capabilities\":[\"local\",\"url\",\"m3u\",\"subsonic-placeholder\",\"jellyfin-placeholder\"]}");
    if (rc == 0) {
        rc = mr_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int mr_handle_create_room(mr_client_t *client, const char *body)
{
    char name[128] = "Music Room";
    mr_room_t *room = NULL;
    lt_buf_t *json = NULL;
    int rc;

    (void)lt_json_get_string(body, "name", name, sizeof(name));
    rc = mr_room_create(&client->server->rooms, name, &room);
    if (rc != 0) {
        return mr_send_error(client, 500, "failed to create room");
    }
    rc = lt_buf_new(512u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "room_id", room->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "join_token", room->join_token, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "owner_token", room->owner_token, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = mr_send_json(client, 201, json);
    }
    lt_buf_free(json);
    return rc;
}

static int mr_handle_sources_post(mr_client_t *client, const char *body)
{
    char type[32] = "";
    char name[128] = "";
    char root[1024] = "";
    char url[1024] = "";
    char source_id[32];
    int rc;
    lt_buf_t *json = NULL;

    (void)lt_json_get_string(body, "type", type, sizeof(type));
    (void)lt_json_get_string(body, "name", name, sizeof(name));
    (void)lt_json_get_string(body, "root", root, sizeof(root));
    (void)lt_json_get_string(body, "url", url, sizeof(url));
    if (strcmp(type, "local") == 0) {
        rc = mr_library_add_source(&client->server->library, "local", name[0] != '\0' ? name : "Local", root, source_id);
        if (rc == 0) {
            (void)mr_library_scan_local(&client->server->library, source_id);
        }
    } else if (strcmp(type, "m3u") == 0) {
        rc = mr_library_add_source(&client->server->library, "m3u", name[0] != '\0' ? name : "Playlist", root, source_id);
        if (rc == 0) {
            (void)mr_library_load_m3u(&client->server->library, source_id, root);
        }
    } else if (strcmp(type, "url") == 0) {
        rc = mr_library_add_source(&client->server->library, "url", name[0] != '\0' ? name : "URL", url, source_id);
        if (rc == 0) {
            rc = mr_library_add_url_track(&client->server->library, source_id, name, url);
        }
    } else {
        return mr_send_error(client, 400, "unsupported source type");
    }
    if (rc != 0) {
        return mr_send_error(client, 400, "invalid source");
    }
    rc = lt_buf_new(1024u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = mr_sources_json(&client->server->library, json);
    if (rc == 0) {
        rc = mr_send_json(client, 201, json);
    }
    lt_buf_free(json);
    return rc;
}

static int mr_handle_room_get(mr_client_t *client, const char *room_id)
{
    mr_room_t *room = mr_room_find(&client->server->rooms, room_id);
    lt_buf_t *json = NULL;
    int rc;

    if (room == NULL) {
        return mr_send_error(client, 404, "room not found");
    }
    rc = lt_buf_new(1024u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = mr_room_snapshot_json(room, &client->server->library, json);
    if (rc == 0) {
        rc = mr_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int mr_handle_search(mr_client_t *client, const lt_http_request_t *request)
{
    char q[256] = "";
    char source[32] = "";
    lt_buf_t *json = NULL;
    int rc;

    (void)lt_http_query_get(request->query, "q", q, sizeof(q));
    (void)lt_http_query_get(request->query, "source", source, sizeof(source));
    rc = lt_buf_new(4096u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = mr_library_search_json(&client->server->library, q, source, 50u, json);
    if (rc == 0) {
        rc = mr_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int mr_handle_media(mr_client_t *client, const char *track_id, const lt_http_request_t *request)
{
    const mr_track_t *track = mr_library_find_track(&client->server->library, track_id);

    if (track == NULL) {
        return mr_send_error(client, 404, "track not found");
    }
    if (track->kind == MR_TRACK_LOCAL) {
        return mr_send_file_response(client, track->uri, request);
    }
    if (track->kind == MR_TRACK_URL) {
        char extra[1400];
        (void)snprintf(extra, sizeof(extra), "Location: %s\r\n", track->uri);
        client->close_after_write = true;
        return lt_http_append_response_head(client->out, 302, "text/plain", 0u, extra);
    }
    return mr_send_error(client, 501, "source proxy not implemented");
}

static int mr_upgrade_ws(mr_client_t *client, const lt_http_request_t *request)
{
    const char *key = lt_http_get_header(request, "Sec-WebSocket-Key");
    char token[MR_TOKEN_LEN] = "";
    const char *room_id = request->path + strlen("/ws/rooms/");
    mr_room_t *room;

    if (key == NULL || lt_http_query_get(request->query, "token", token, sizeof(token)) != 0) {
        return mr_send_error(client, 400, "missing websocket token");
    }
    room = mr_room_find(&client->server->rooms, room_id);
    if (room == NULL || !mr_room_token_can_join(room, token)) {
        return mr_send_error(client, 403, "room token rejected");
    }
    client->websocket = true;
    client->close_after_write = false;
    (void)snprintf(client->room_id, sizeof(client->room_id), "%s", room_id);
    (void)snprintf(client->token, sizeof(client->token), "%s", token);
    return lt_ws_append_handshake_response(client->out, key);
}

static int mr_handle_request(mr_client_t *client, const lt_http_request_t *request, const char *body)
{
    lt_buf_t *json = NULL;
    int rc;

    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return mr_send_health(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/sources") == 0) {
        rc = lt_buf_new(1024u, &json);
        if (rc != 0) {
            return rc;
        }
        rc = mr_sources_json(&client->server->library, json);
        if (rc == 0) {
            rc = mr_send_json(client, 200, json);
        }
        lt_buf_free(json);
        return rc;
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/sources") == 0) {
        return mr_handle_sources_post(client, body);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/search") == 0) {
        return mr_handle_search(client, request);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/rooms") == 0) {
        return mr_handle_create_room(client, body);
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/api/rooms/", 11u) == 0) {
        return mr_handle_room_get(client, request->path + 11u);
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/media/", 7u) == 0) {
        return mr_handle_media(client, request->path + 7u, request);
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/ws/rooms/", 10u) == 0) {
        return mr_upgrade_ws(client, request);
    }
    if (strcmp(request->method, "GET") == 0) {
        return mr_send_static(client, request);
    }
    return mr_send_error(client, 405, "method not allowed");
}

static void mr_handle_ws_text(mr_client_t *client, const char *text)
{
    char event[64] = "";
    mr_room_t *room = mr_room_find(&client->server->rooms, client->room_id);

    if (room == NULL || lt_json_get_string(text, "event", event, sizeof(event)) != 0) {
        return;
    }
    if (strcmp(event, "join") == 0) {
        char name[64] = "Listener";
        bool owner = false;
        (void)lt_json_get_string(text, "name", name, sizeof(name));
        if (client->session_id[0] == '\0' &&
            mr_room_join(room, client->token, name, client->session_id, &owner) == 0) {
            mr_broadcast_room(client->server, room, "member_changed");
        }
    } else if (strcmp(event, "enqueue") == 0) {
        char track_id[32] = "";
        (void)lt_json_get_string(text, "track_id", track_id, sizeof(track_id));
        if (mr_room_enqueue(room, &client->server->library, track_id,
                            client->session_id[0] != '\0' ? client->session_id : "listener") == 0) {
            mr_broadcast_room(client->server, room, "queue_changed");
        }
    } else if (strcmp(event, "play") == 0) {
        if (mr_room_play(room, client->token, mr_now_ms()) == 0) {
            mr_broadcast_room(client->server, room, "playback_changed");
        }
    } else if (strcmp(event, "pause") == 0) {
        if (mr_room_pause(room, client->token, mr_now_ms()) == 0) {
            mr_broadcast_room(client->server, room, "playback_changed");
        }
    } else if (strcmp(event, "seek") == 0) {
        int64_t pos = 0;
        (void)lt_json_get_int64(text, "position_ms", &pos);
        if (mr_room_seek(room, client->token, pos, mr_now_ms()) == 0) {
            mr_broadcast_room(client->server, room, "playback_changed");
        }
    } else if (strcmp(event, "vote_skip") == 0) {
        if (mr_room_vote_skip(room, client->session_id) == 0) {
            mr_broadcast_room(client->server, room, "queue_changed");
        }
    } else if (strcmp(event, "clock_ping") == 0) {
        lt_buf_t *reply = NULL;
        if (lt_buf_new(128u, &reply) == 0) {
            (void)lt_buf_append_cstr(reply, "{");
            (void)lt_json_append_key_string(reply, "event", "clock_pong", false);
            (void)lt_json_append_key_int(reply, "server_time_ms", mr_now_ms(), true);
            (void)lt_buf_append_cstr(reply, "}");
            (void)lt_ws_append_text(client->out, lt_buf_data(reply));
            lt_buf_free(reply);
        }
    }
}

static int mr_process_ws(mr_client_t *client)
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
        if (rc != 0) {
            return rc;
        }
        if (frame.payload_len >= sizeof(payload)) {
            return -ENOSPC;
        }
        if (frame.opcode == LT_WS_TEXT) {
            rc = lt_ws_unmask_payload(&frame, (const unsigned char *)lt_buf_data(client->in), payload, sizeof(payload));
            if (rc == 0) {
                mr_handle_ws_text(client, payload);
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

static int mr_process_http(mr_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    const char *body;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in), &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return mr_send_error(client, 400, "bad request");
    }
    body = lt_buf_data(client->in) + request.body_offset;
    rc = mr_handle_request(client, &request, body);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static void mr_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    mr_client_t *client = (mr_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        mr_client_destroy(client);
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
                mr_client_destroy(client);
                return;
            }
            if (n == 0) {
                mr_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > MR_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                mr_client_destroy(client);
                return;
            }
        }
        if (client->websocket) {
            if (mr_process_ws(client) != 0) {
                mr_client_destroy(client);
                return;
            }
        } else if (mr_process_http(client) != 0) {
            mr_client_destroy(client);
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
                mr_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        while (lt_buf_size(client->out) == 0u && client->file_fd >= 0 && client->file_remaining > 0u) {
            char chunk[16384];
            size_t want = client->file_remaining > sizeof(chunk) ? sizeof(chunk) : (size_t)client->file_remaining;
            ssize_t n = read(client->file_fd, chunk, want);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                mr_client_destroy(client);
                return;
            }
            if (n == 0) {
                close(client->file_fd);
                client->file_fd = -1;
                client->file_remaining = 0u;
                break;
            }
            client->file_remaining -= (uint64_t)n;
            if (lt_buf_append(client->out, chunk, (size_t)n) != 0) {
                mr_client_destroy(client);
                return;
            }
            while (lt_buf_size(client->out) > 0u) {
                ssize_t written = write(fd, lt_buf_data(client->out), lt_buf_size(client->out));
                if (written < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    }
                    if (errno == EINTR) {
                        continue;
                    }
                    mr_client_destroy(client);
                    return;
                }
                if (written == 0) {
                    break;
                }
                (void)lt_buf_consume(client->out, (size_t)written);
            }
            if (lt_buf_size(client->out) > 0u) {
                break;
            }
        }
        if (client->file_fd >= 0 && client->file_remaining == 0u && lt_buf_size(client->out) == 0u) {
            close(client->file_fd);
            client->file_fd = -1;
        }
        if (lt_buf_size(client->out) == 0u && client->file_fd < 0 && client->close_after_write) {
            mr_client_destroy(client);
            return;
        }
    }
    mr_client_refresh_events(client);
}

static void mr_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    mr_server_t *server = (mr_server_t *)user_data;

    (void)loop;
    (void)watch;
    (void)events;
    for (;;) {
        mr_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= MR_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (mr_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->fd = client_fd;
        client->file_fd = -1;
        if (lt_buf_new(4096u, &client->in) != 0 || lt_buf_new(4096u, &client->out) != 0 ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, mr_client_cb, client, &client->watch) != 0) {
            mr_client_destroy(client);
            continue;
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
    }
}

static int mr_server_load_config(mr_server_t *server, const char *config_path)
{
    lt_config_t *config = NULL;
    const char *value;
    int port;

    if (config_path == NULL) {
        return 0;
    }
    if (lt_config_load(config_path, &config) != 0) {
        return -EINVAL;
    }
    if (lt_config_get_string(config, "server", "host", &value) == 0) {
        (void)snprintf(server->host, sizeof(server->host), "%s", value);
    }
    if (lt_config_get_int(config, "server", "port", &port) == 0 && port > 0 && port <= 65535) {
        server->port = (uint16_t)port;
    }
    if (lt_config_get_string(config, "sources", "local", &value) == 0) {
        char source_id[32];
        if (mr_library_add_source(&server->library, "local", "Local Library", value, source_id) == 0) {
            (void)mr_library_scan_local(&server->library, source_id);
        }
    }
    if (lt_config_get_string(config, "sources", "m3u", &value) == 0) {
        char source_id[32];
        if (mr_library_add_source(&server->library, "m3u", "Playlist", value, source_id) == 0) {
            (void)mr_library_load_m3u(&server->library, source_id, value);
        }
    }
    lt_config_free(config);
    return 0;
}

static void mr_stop_cb(lt_loop_t *loop, lt_signal_t *signal_watch, int signo, void *user_data)
{
    (void)signal_watch;
    (void)signo;
    (void)user_data;
    lt_loop_stop(loop);
}

static int mr_server_start(mr_server_t *server)
{
    int rc;

    rc = lt_loop_new(&server->loop);
    if (rc != 0) {
        lt_log_error("failed to create loop: %s", lt_strerror(rc));
        return rc;
    }
    rc = lt_tcp_listen(server->host, server->port, 128, &server->listen_fd);
    if (rc != 0) {
        lt_log_error("failed to listen on %s:%u: %s", server->host, (unsigned)server->port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->listen_fd, LT_FD_READABLE, mr_accept_cb, server, &server->listen_watch);
    if (rc != 0) {
        lt_log_error("failed to watch listen fd: %s", lt_strerror(rc));
        return rc;
    }
    (void)lt_signal_new(server->loop, SIGINT, mr_stop_cb, server, &server->sigint_watch);
    (void)lt_signal_new(server->loop, SIGTERM, mr_stop_cb, server, &server->sigterm_watch);
    lt_log_info("musicroomd listening on http://%s:%u", server->host, (unsigned)server->port);
    return lt_loop_run(server->loop);
}

static void mr_server_cleanup(mr_server_t *server)
{
    while (server->clients != NULL) {
        mr_client_destroy(server->clients);
    }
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
    mr_server_t server;
    const char *config_path = NULL;
    const char *music_dir = NULL;
    const char *m3u_path = NULL;
    bool help = false;
    int port = 8080;
    lt_option_t options[] = {
        {"config", 'c', LT_OPT_STRING, &config_path, "configuration file"},
        {"music-dir", 'm', LT_OPT_STRING, &music_dir, "local music directory"},
        {"m3u", 'u', LT_OPT_STRING, &m3u_path, "M3U playlist file"},
        {"port", 'p', LT_OPT_INT, &port, "listen port"},
        {"help", 'h', LT_OPT_BOOL, &help, "show usage"},
    };
    int rc;

    memset(&server, 0, sizeof(server));
    server.listen_fd = -1;
    (void)snprintf(server.host, sizeof(server.host), "%s", "127.0.0.1");
    server.port = 8080u;
    mr_library_init(&server.library);
    mr_room_manager_init(&server.rooms);

    rc = lt_options_parse(options, sizeof(options) / sizeof(options[0]), argc, argv, NULL);
    if (rc != 0 || help) {
        lt_options_print_usage(rc == 0 ? stdout : stderr, argv[0], options, sizeof(options) / sizeof(options[0]));
        return rc == 0 ? 0 : 1;
    }
    if (port > 0 && port <= 65535) {
        server.port = (uint16_t)port;
    }
    (void)mr_server_load_config(&server, config_path);
    if (music_dir != NULL) {
        char source_id[32];
        if (mr_library_add_source(&server.library, "local", "Local Library", music_dir, source_id) == 0) {
            (void)mr_library_scan_local(&server.library, source_id);
        }
    }
    if (m3u_path != NULL) {
        char source_id[32];
        if (mr_library_add_source(&server.library, "m3u", "Playlist", m3u_path, source_id) == 0) {
            (void)mr_library_load_m3u(&server.library, source_id, m3u_path);
        }
    }

    rc = mr_server_start(&server);
    mr_server_cleanup(&server);
    return rc == 0 ? 0 : 1;
}
