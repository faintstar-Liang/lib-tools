#include "na_core.h"

#include <tools/tools.h>

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef NA_WEB_ROOT
#define NA_WEB_ROOT "apps/netaudit/web"
#endif

#define NA_MAX_CLIENTS 128
#define NA_READ_LIMIT (512u * 1024u)
#define NA_OUT_LIMIT (2u * 1024u * 1024u)
#define NA_NFLOG_GROUPS 4

typedef struct na_client na_client_t;

typedef struct na_server {
    lt_loop_t *loop;
    int listen_fd;
    lt_fd_t *listen_watch;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    lt_timer_t *sample_timer;
    na_client_t *clients;
    size_t client_count;
    na_core_t core;
    lt_packet_sampler_t *sampler;
    lt_nflog_t *nflogs[NA_NFLOG_GROUPS];
    lt_nft_audit_options_t nft_options;
    char host[64];
    uint16_t port;
    char iface[64];
    char token[65];
    bool token_enabled;
    bool capture_packet;
    bool capture_nflog;
    bool audit_hook_auto;
    bool audit_hook_installed;
    char hook_status[128];
} na_server_t;

struct na_client {
    na_server_t *server;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    bool websocket;
    bool close_after_write;
    na_client_t *next;
};

static const char *na_arg_value(int argc, char **argv, int *index, const char *name)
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

static void na_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst != NULL && dst_size > 0u) {
        (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
    }
}

static int na_parse_u16(const char *text, uint16_t *out)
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

static void na_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s serve [--bind HOST] [--port N] [--iface IFACE] [--capture packet|nflog|both|off] [--audit-hook off|on|auto] [--token off|auto|TOKEN]\n"
            "  %s watch [--iface IFACE] [--json]\n"
            "  %s hook install|remove|status [--group-base N] [--snaplen N]\n"
            "  %s flows [--json]\n"
            "  %s events [--json]\n"
            "  %s report [--format json|html] [--output FILE]\n",
            program, program, program, program, program, program);
}

static void na_client_refresh(na_client_t *client)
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

static void na_client_destroy(na_client_t *client)
{
    na_client_t **cursor;

    if (client == NULL) {
        return;
    }
    if (client->server != NULL) {
        cursor = &client->server->clients;
        while (*cursor != NULL) {
            if (*cursor == client) {
                *cursor = client->next;
                client->server->client_count--;
                break;
            }
            cursor = &(*cursor)->next;
        }
    }
    lt_fd_free(client->watch);
    if (client->fd >= 0) {
        close(client->fd);
    }
    lt_buf_free(client->in);
    lt_buf_free(client->out);
    free(client);
}

static int na_send_error(na_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static int na_send_json(na_client_t *client, int status, lt_buf_t *json)
{
    int rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8",
                                          (uint64_t)lt_buf_size(json), "Cache-Control: no-store\r\n");

    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static int na_send_body(na_client_t *client, int status, const char *type, lt_buf_t *body)
{
    int rc = lt_http_append_response_head(client->out, status, type,
                                          (uint64_t)lt_buf_size(body), "Cache-Control: no-store\r\n");

    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    return rc;
}

static bool na_request_authorized(na_client_t *client, const lt_http_request_t *request)
{
    char token[128];
    const char *header;

    if (!client->server->token_enabled) {
        return true;
    }
    header = lt_http_get_header(request, "X-Netaudit-Token");
    if (header != NULL && strcmp(header, client->server->token) == 0) {
        return true;
    }
    return lt_http_query_get(request->query, "token", token, sizeof(token)) == 0 &&
           strcmp(token, client->server->token) == 0;
}

static int na_read_file_all(const char *path, lt_buf_t *out)
{
    struct stat st;
    int fd;
    char chunk[8192];

    if (path == NULL || out == NULL) {
        return -EINVAL;
    }
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 2 * 1024 * 1024) {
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

static int na_send_static(na_client_t *client, const lt_http_request_t *request)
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
        lt_path_join_under_root(NA_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return na_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(8192u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = na_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return na_send_error(client, 404, "file not found");
    }
    rc = na_send_body(client, 200, lt_path_mime_type(path), body);
    lt_buf_free(body);
    return rc;
}

static int na_send_core_json(na_client_t *client, int (*builder)(const na_core_t *, lt_buf_t *))
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(262144u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = builder(&client->server->core, json);
    if (rc == 0) {
        rc = na_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int na_send_health(na_client_t *client)
{
    return na_send_core_json(client, na_core_health_json);
}

static int na_send_capabilities(na_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(4096u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = na_core_capabilities_json(json);
    if (rc == 0) {
        rc = na_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int na_send_flows(na_client_t *client, const lt_http_request_t *request)
{
    char hook[64] = "";
    char limit_text[32] = "";
    size_t limit = 0u;
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(262144u, &json);

    if (rc != 0) {
        return rc;
    }
    (void)lt_http_query_get(request->query, "hook", hook, sizeof(hook));
    if (lt_http_query_get(request->query, "limit", limit_text, sizeof(limit_text)) == 0) {
        limit = (size_t)strtoul(limit_text, NULL, 10);
    }
    rc = na_core_flows_json(&client->server->core, hook, limit, json);
    if (rc == 0) {
        rc = na_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int na_send_events(na_client_t *client, const lt_http_request_t *request)
{
    char severity[64] = "";
    char limit_text[32] = "";
    size_t limit = 0u;
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(262144u, &json);

    if (rc != 0) {
        return rc;
    }
    (void)lt_http_query_get(request->query, "severity", severity, sizeof(severity));
    if (lt_http_query_get(request->query, "limit", limit_text, sizeof(limit_text)) == 0) {
        limit = (size_t)strtoul(limit_text, NULL, 10);
    }
    rc = na_core_events_json(&client->server->core, severity, limit, json);
    if (rc == 0) {
        rc = na_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int na_send_hooks_status(na_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(2048u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "installed_by_server", client->server->audit_hook_installed, false);
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "nflog_enabled", client->server->capture_nflog, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "status", client->server->hook_status, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "group_base", client->server->nft_options.group_base, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "snaplen", client->server->nft_options.snaplen, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = na_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int na_http_hook_action(na_client_t *client, lt_nft_action_t action)
{
    char command[LT_NFT_COMMAND_LEN];
    lt_buf_t *json = NULL;
    int rc;

    if (!client->server->token_enabled && strcmp(client->server->host, "127.0.0.1") != 0 &&
        strcmp(client->server->host, "::1") != 0) {
        return na_send_error(client, 403, "hook mutation requires token on non-loopback bind");
    }
    rc = lt_nft_audit_run(action, &client->server->nft_options, command, sizeof(command));
    if (rc == 0 && action == LT_NFT_ACTION_INSTALL) {
        client->server->audit_hook_installed = true;
        na_copy(client->server->hook_status, sizeof(client->server->hook_status), "installed");
    } else if (rc == 0 && action == LT_NFT_ACTION_REMOVE) {
        client->server->audit_hook_installed = false;
        na_copy(client->server->hook_status, sizeof(client->server->hook_status), "removed");
    }
    if (lt_buf_new(4096u, &json) != 0) {
        return -ENOMEM;
    }
    (void)lt_buf_append_cstr(json, "{");
    (void)lt_json_append_key_bool(json, "ok", rc == 0, false);
    (void)lt_json_append_key_string(json, "error", rc == 0 ? "" : lt_strerror(rc), true);
    (void)lt_json_append_key_string(json, "command", command, true);
    (void)lt_buf_append_cstr(json, "}");
    rc = na_send_json(client, rc == 0 ? 200 : 500, json);
    lt_buf_free(json);
    return rc;
}

static int na_send_report(na_client_t *client, const lt_http_request_t *request)
{
    char format[32] = "json";
    lt_buf_t *body = NULL;
    int rc = lt_buf_new(262144u, &body);

    if (rc != 0) {
        return rc;
    }
    (void)lt_http_query_get(request->query, "format", format, sizeof(format));
    if (strcmp(format, "html") == 0) {
        rc = na_core_report_html(&client->server->core, body);
        if (rc == 0) {
            rc = na_send_body(client, 200, "text/html; charset=utf-8", body);
        }
    } else {
        rc = na_core_report_json(&client->server->core, body);
        if (rc == 0) {
            rc = na_send_json(client, 200, body);
        }
    }
    lt_buf_free(body);
    return rc;
}

static int na_upgrade_ws(na_client_t *client, const lt_http_request_t *request)
{
    const char *key = lt_http_get_header(request, "Sec-WebSocket-Key");

    if (!na_request_authorized(client, request)) {
        return na_send_error(client, 403, "forbidden");
    }
    if (key == NULL) {
        return na_send_error(client, 400, "missing websocket key");
    }
    client->websocket = true;
    client->close_after_write = false;
    return lt_ws_append_handshake_response(client->out, key);
}

static int na_handle_request(na_client_t *client, const lt_http_request_t *request)
{
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return na_send_health(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/capabilities") == 0) {
        return na_send_capabilities(client);
    }
    if (strncmp(request->path, "/api/", 5u) == 0 && !na_request_authorized(client, request)) {
        return na_send_error(client, 403, "forbidden");
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/snapshot") == 0) {
        return na_send_core_json(client, na_core_snapshot_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/flows") == 0) {
        return na_send_flows(client, request);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/events") == 0) {
        return na_send_events(client, request);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/findings") == 0) {
        return na_send_core_json(client, na_core_findings_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/history") == 0) {
        return na_send_core_json(client, na_core_snapshot_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/hooks/status") == 0) {
        return na_send_hooks_status(client);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/hooks/install") == 0) {
        return na_http_hook_action(client, LT_NFT_ACTION_INSTALL);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/hooks/remove") == 0) {
        return na_http_hook_action(client, LT_NFT_ACTION_REMOVE);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/report") == 0) {
        return na_send_report(client, request);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/ws/audit") == 0) {
        return na_upgrade_ws(client, request);
    }
    if (strcmp(request->method, "GET") == 0) {
        return na_send_static(client, request);
    }
    return na_send_error(client, 405, "method not allowed");
}

static void na_ws_send_simple(na_client_t *client, const char *event, const char *message)
{
    lt_buf_t *json = NULL;

    if (lt_buf_new(1024u, &json) != 0) {
        return;
    }
    if (lt_buf_append_cstr(json, "{") == 0 &&
        lt_json_append_key_string(json, "event", event, false) == 0 &&
        lt_json_append_key_string(json, "message", message == NULL ? "" : message, true) == 0 &&
        lt_json_append_key_int(json, "server_time_ms", lt_time_wall_ms(), true) == 0 &&
        lt_buf_append_cstr(json, "}") == 0) {
        (void)lt_ws_append_text(client->out, lt_buf_data(json));
    }
    lt_buf_free(json);
}

static void na_ws_send_snapshot(na_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc;

    if (lt_buf_size(client->out) > NA_OUT_LIMIT / 2u || lt_buf_new(262144u, &json) != 0) {
        return;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "event", "snapshot", false);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"snapshot\":");
    rc = rc != 0 ? rc : na_core_snapshot_json(&client->server->core, json);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        (void)lt_ws_append_text(client->out, lt_buf_data(json));
    }
    lt_buf_free(json);
}

static void na_broadcast_snapshot(na_server_t *server)
{
    na_client_t *client;

    for (client = server->clients; client != NULL; client = client->next) {
        if (client->websocket) {
            na_ws_send_snapshot(client);
            na_client_refresh(client);
        }
    }
}

static void na_handle_ws_text(na_client_t *client, const char *text)
{
    char event[64] = "";

    if (lt_json_get_string(text, "event", event, sizeof(event)) != 0) {
        return;
    }
    if (strcmp(event, "ping") == 0) {
        na_ws_send_simple(client, "pong", "");
    } else if (strcmp(event, "hello") == 0 || strcmp(event, "set_filter") == 0 ||
               strcmp(event, "set_view") == 0) {
        na_ws_send_snapshot(client);
    } else {
        na_ws_send_simple(client, "error", "unknown event");
    }
    na_client_refresh(client);
}

static int na_process_ws(na_client_t *client)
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
                na_handle_ws_text(client, payload);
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

static int na_process_http(na_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in), &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return na_send_error(client, 400, "bad request");
    }
    rc = na_handle_request(client, &request);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static void na_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    na_client_t *client = (na_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        na_client_destroy(client);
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
                na_client_destroy(client);
                return;
            }
            if (n == 0) {
                na_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > NA_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                na_client_destroy(client);
                return;
            }
        }
        if (client->websocket) {
            if (na_process_ws(client) != 0) {
                na_client_destroy(client);
                return;
            }
        } else if (na_process_http(client) != 0) {
            na_client_destroy(client);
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
                na_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && client->close_after_write) {
            na_client_destroy(client);
            return;
        }
    }
    if (lt_buf_size(client->out) > NA_OUT_LIMIT) {
        na_client_destroy(client);
        return;
    }
    na_client_refresh(client);
}

static void na_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    na_server_t *server = (na_server_t *)user_data;

    (void)loop;
    (void)watch;
    (void)events;
    for (;;) {
        na_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= NA_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (na_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->fd = client_fd;
        if (lt_buf_new(4096u, &client->in) != 0 ||
            lt_buf_new(4096u, &client->out) != 0 ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, na_client_cb, client, &client->watch) != 0) {
            na_client_destroy(client);
            continue;
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
    }
}

static void na_packet_cb(const lt_packet_info_t *info, const void *data, size_t len, void *user_data)
{
    na_server_t *server = (na_server_t *)user_data;

    (void)na_core_ingest_packet(&server->core, info, data, len);
}

static void na_poll_nflog(na_server_t *server)
{
    size_t i;

    for (i = 0u; i < NA_NFLOG_GROUPS; i++) {
        uint32_t count = 0u;
        while (server->nflogs[i] != NULL && count++ < 128u) {
            lt_nflog_packet_t packet;
            int rc = lt_nflog_recv(server->nflogs[i], &packet);
            if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
                break;
            }
            if (rc != 0) {
                break;
            }
            (void)na_core_ingest_packet(&server->core, &packet.info, packet.payload, packet.payload_len);
        }
    }
}

static void na_sample_timer_cb(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    na_server_t *server = (na_server_t *)user_data;

    (void)loop;
    (void)timer;
    if (server->sampler != NULL) {
        (void)lt_packet_sampler_poll_cb(server->sampler, 512u, na_packet_cb, server);
    }
    if (server->capture_nflog) {
        na_poll_nflog(server);
    }
    (void)na_core_sample_system(&server->core);
    (void)na_core_expire(&server->core, lt_time_wall_ms());
    na_broadcast_snapshot(server);
}

static int na_server_capture_start(na_server_t *server)
{
    int rc = 0;

    if (server->capture_packet) {
        rc = lt_packet_sampler_open(server->iface[0] == '\0' ? NULL : server->iface, 192u, &server->sampler);
        if (rc != 0) {
            lt_log_warn("netaudit AF_PACKET unavailable: %s", lt_strerror(rc));
            rc = 0;
        }
    }
    if (server->audit_hook_auto) {
        char command[LT_NFT_COMMAND_LEN];
        rc = lt_nft_audit_run(LT_NFT_ACTION_INSTALL, &server->nft_options, command, sizeof(command));
        if (rc == 0) {
            server->audit_hook_installed = true;
            na_copy(server->hook_status, sizeof(server->hook_status), "installed");
        } else {
            na_copy(server->hook_status, sizeof(server->hook_status), lt_strerror(rc));
            lt_log_warn("netaudit nft hook unavailable: %s", lt_strerror(rc));
        }
        rc = 0;
    }
    if (server->capture_nflog) {
        size_t i;
        for (i = 0u; i < NA_NFLOG_GROUPS; i++) {
            int open_rc = lt_nflog_open((uint16_t)(server->nft_options.group_base + i),
                                        server->nft_options.snaplen, &server->nflogs[i]);
            if (open_rc != 0) {
                lt_log_warn("netaudit NFLOG group %u unavailable: %s",
                            (unsigned)(server->nft_options.group_base + i), lt_strerror(open_rc));
            }
        }
    }
    return rc;
}

static int na_server_start(na_server_t *server)
{
    int rc;

    rc = lt_loop_new(&server->loop);
    if (rc != 0) {
        return rc;
    }
    rc = na_server_capture_start(server);
    if (rc != 0) {
        return rc;
    }
    rc = lt_tcp_listen(server->host, server->port, 128, &server->listen_fd);
    if (rc != 0) {
        lt_log_error("netaudit listen failed on %s:%u: %s", server->host, (unsigned)server->port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->listen_fd, LT_FD_READABLE, na_accept_cb, server, &server->listen_watch);
    if (rc != 0) {
        return rc;
    }
    rc = lt_timer_new(server->loop, 500u, 1000u, na_sample_timer_cb, server, &server->sample_timer);
    if (rc != 0) {
        return rc;
    }
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    lt_log_info("netaudit listening on http://%s:%u", server->host, (unsigned)server->port);
    return lt_loop_run(server->loop);
}

static void na_server_cleanup(na_server_t *server)
{
    size_t i;

    while (server->clients != NULL) {
        na_client_destroy(server->clients);
    }
    lt_timer_free(server->sample_timer);
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->listen_watch);
    if (server->listen_fd >= 0) {
        close(server->listen_fd);
    }
    lt_packet_sampler_free(server->sampler);
    for (i = 0u; i < NA_NFLOG_GROUPS; i++) {
        lt_nflog_free(server->nflogs[i]);
    }
    if (server->audit_hook_installed) {
        (void)lt_nft_audit_run(LT_NFT_ACTION_REMOVE, &server->nft_options, NULL, 0u);
    }
    lt_loop_free(server->loop);
    na_core_free(&server->core);
}

static void na_server_defaults(na_server_t *server)
{
    memset(server, 0, sizeof(*server));
    server->listen_fd = -1;
    na_copy(server->host, sizeof(server->host), "127.0.0.1");
    server->port = 8092u;
    server->capture_packet = true;
    server->capture_nflog = false;
    server->audit_hook_auto = false;
    na_copy(server->hook_status, sizeof(server->hook_status), "off");
    lt_nft_audit_options_defaults(&server->nft_options);
}

static int na_apply_token_option(na_server_t *server, const char *value)
{
    if (value == NULL || strcmp(value, "off") == 0) {
        server->token_enabled = false;
        server->token[0] = '\0';
    } else if (strcmp(value, "auto") == 0) {
        server->token_enabled = true;
        if (lt_random_hex(server->token, sizeof(server->token), 16u) != 0) {
            return -EIO;
        }
        printf("netaudit admin token: %s\n", server->token);
    } else {
        server->token_enabled = true;
        na_copy(server->token, sizeof(server->token), value);
    }
    return 0;
}

static int na_run_serve(int argc, char **argv)
{
    na_server_t server;
    int i;
    int rc;

    na_server_defaults(&server);
    rc = na_core_init(&server.core, NULL);
    if (rc != 0) {
        return rc;
    }
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = na_arg_value(argc, argv, &i, "--bind")) != NULL) {
            na_copy(server.host, sizeof(server.host), value);
        } else if ((value = na_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (na_parse_u16(value, &server.port) != 0) {
                na_core_free(&server.core);
                return -EINVAL;
            }
        } else if ((value = na_arg_value(argc, argv, &i, "--iface")) != NULL) {
            na_copy(server.iface, sizeof(server.iface), value);
        } else if ((value = na_arg_value(argc, argv, &i, "--capture")) != NULL) {
            server.capture_packet = strcmp(value, "packet") == 0 || strcmp(value, "both") == 0;
            server.capture_nflog = strcmp(value, "nflog") == 0 || strcmp(value, "both") == 0;
            if (strcmp(value, "off") == 0) {
                server.capture_packet = false;
                server.capture_nflog = false;
            }
        } else if ((value = na_arg_value(argc, argv, &i, "--audit-hook")) != NULL) {
            if (strcmp(value, "auto") == 0 || strcmp(value, "on") == 0) {
                server.audit_hook_auto = true;
                server.capture_nflog = true;
            } else {
                server.audit_hook_auto = false;
            }
        } else if ((value = na_arg_value(argc, argv, &i, "--token")) != NULL) {
            rc = na_apply_token_option(&server, value);
            if (rc != 0) {
                na_core_free(&server.core);
                return rc;
            }
        } else if (strcmp(argv[i], "--help") == 0) {
            na_usage(stdout, argv[0]);
            na_core_free(&server.core);
            return 0;
        } else {
            na_usage(stderr, argv[0]);
            na_core_free(&server.core);
            return -EINVAL;
        }
    }
    if (!server.token_enabled && (strcmp(server.host, "0.0.0.0") == 0 || strcmp(server.host, "::") == 0)) {
        rc = na_apply_token_option(&server, "auto");
        if (rc != 0) {
            na_core_free(&server.core);
            return rc;
        }
    }
    rc = na_server_start(&server);
    na_server_cleanup(&server);
    return rc;
}

static int na_run_hook(int argc, char **argv)
{
    lt_nft_audit_options_t options;
    lt_nft_action_t action;
    char command[LT_NFT_COMMAND_LEN];
    int i;
    int rc;

    if (argc < 3) {
        return -EINVAL;
    }
    if (strcmp(argv[2], "install") == 0) {
        action = LT_NFT_ACTION_INSTALL;
    } else if (strcmp(argv[2], "remove") == 0) {
        action = LT_NFT_ACTION_REMOVE;
    } else if (strcmp(argv[2], "status") == 0) {
        action = LT_NFT_ACTION_STATUS;
    } else {
        return -EINVAL;
    }
    lt_nft_audit_options_defaults(&options);
    for (i = 3; i < argc; i++) {
        const char *value;
        if ((value = na_arg_value(argc, argv, &i, "--group-base")) != NULL) {
            options.group_base = (uint16_t)strtoul(value, NULL, 10);
        } else if ((value = na_arg_value(argc, argv, &i, "--snaplen")) != NULL) {
            options.snaplen = (uint32_t)strtoul(value, NULL, 10);
        }
    }
    rc = lt_nft_audit_run(action, &options, command, sizeof(command));
    if (rc == 0) {
        fputs(command, stdout);
    }
    return rc;
}

static int na_write_output(const char *path, lt_buf_t *body)
{
    int fd;
    size_t off = 0u;

    if (path == NULL || path[0] == '\0') {
        fwrite(lt_buf_data(body), 1u, lt_buf_size(body), stdout);
        if (lt_buf_size(body) == 0u || lt_buf_data(body)[lt_buf_size(body) - 1u] != '\n') {
            fputc('\n', stdout);
        }
        return 0;
    }
    fd = open(path, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
    if (fd < 0) {
        return -errno;
    }
    while (off < lt_buf_size(body)) {
        ssize_t n = write(fd, lt_buf_data(body) + off, lt_buf_size(body) - off);
        if (n < 0) {
            int rc;
            if (errno == EINTR) {
                continue;
            }
            rc = -errno;
            close(fd);
            return rc;
        }
        off += (size_t)n;
    }
    close(fd);
    return 0;
}

static int na_run_empty_core_json(int argc, char **argv, const char *kind)
{
    na_core_t core;
    lt_buf_t *body = NULL;
    int rc;
    (void)argc;
    (void)argv;

    rc = na_core_init(&core, NULL);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_new(262144u, &body);
    if (rc == 0) {
        if (strcmp(kind, "flows") == 0) {
            rc = na_core_flows_json(&core, "", 0u, body);
        } else {
            rc = na_core_events_json(&core, "info", 0u, body);
        }
    }
    if (rc == 0) {
        rc = na_write_output(NULL, body);
    }
    lt_buf_free(body);
    na_core_free(&core);
    return rc;
}

static int na_run_report(int argc, char **argv)
{
    na_core_t core;
    lt_buf_t *body = NULL;
    const char *format = "json";
    const char *output = NULL;
    int i;
    int rc;

    rc = na_core_init(&core, NULL);
    if (rc != 0) {
        return rc;
    }
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = na_arg_value(argc, argv, &i, "--format")) != NULL) {
            format = value;
        } else if ((value = na_arg_value(argc, argv, &i, "--output")) != NULL) {
            output = value;
        }
    }
    rc = lt_buf_new(262144u, &body);
    if (rc == 0) {
        rc = strcmp(format, "html") == 0 ? na_core_report_html(&core, body) : na_core_report_json(&core, body);
    }
    if (rc == 0) {
        rc = na_write_output(output, body);
    }
    lt_buf_free(body);
    na_core_free(&core);
    return rc;
}

static int na_run_watch(int argc, char **argv)
{
    lt_packet_sampler_t *sampler = NULL;
    na_core_t core;
    na_server_t watch_server;
    char iface[64] = "";
    bool json_mode = false;
    int i;
    int rc;

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = na_arg_value(argc, argv, &i, "--iface")) != NULL) {
            na_copy(iface, sizeof(iface), value);
        } else if (strcmp(argv[i], "--json") == 0) {
            json_mode = true;
        }
    }
    rc = na_core_init(&core, NULL);
    if (rc != 0) {
        return rc;
    }
    memset(&watch_server, 0, sizeof(watch_server));
    watch_server.core = core;
    rc = lt_packet_sampler_open(iface[0] == '\0' ? NULL : iface, 192u, &sampler);
    if (rc != 0) {
        na_core_free(&core);
        return rc;
    }
    for (;;) {
        lt_buf_t *out = NULL;
        (void)lt_packet_sampler_poll_cb(sampler, 512u, na_packet_cb, &watch_server);
        (void)na_core_sample_system(&watch_server.core);
        if (lt_buf_new(262144u, &out) == 0) {
            (void)na_core_snapshot_json(&watch_server.core, out);
            if (json_mode) {
                puts(lt_buf_data(out));
            } else {
                printf("packets=%llu flows=%zu events=%zu findings=%zu\n",
                       (unsigned long long)watch_server.core.packets, watch_server.core.flows.count,
                       watch_server.core.event_count, watch_server.core.finding_count);
            }
            lt_buf_free(out);
        }
        sleep(1u);
    }
    lt_packet_sampler_free(sampler);
    na_core_free(&watch_server.core);
    return 0;
}

int main(int argc, char **argv)
{
    int rc;

    if (argc < 2 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "help") == 0) {
        na_usage(argc >= 2 ? stdout : stderr, argv[0]);
        return argc >= 2 ? 0 : 1;
    }
    if (strcmp(argv[1], "serve") == 0) {
        rc = na_run_serve(argc, argv);
    } else if (strcmp(argv[1], "hook") == 0) {
        rc = na_run_hook(argc, argv);
    } else if (strcmp(argv[1], "flows") == 0) {
        rc = na_run_empty_core_json(argc, argv, "flows");
    } else if (strcmp(argv[1], "events") == 0) {
        rc = na_run_empty_core_json(argc, argv, "events");
    } else if (strcmp(argv[1], "report") == 0) {
        rc = na_run_report(argc, argv);
    } else if (strcmp(argv[1], "watch") == 0) {
        rc = na_run_watch(argc, argv);
    } else {
        na_usage(stderr, argv[0]);
        rc = -EINVAL;
    }
    if (rc != 0) {
        fprintf(stderr, "netaudit: %s\n", lt_strerror(rc));
    }
    return rc == 0 ? 0 : 1;
}
