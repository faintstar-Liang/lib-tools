#include "nd_core.h"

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

#ifndef ND_WEB_ROOT
#define ND_WEB_ROOT "apps/netdashd/web"
#endif

#define ND_MAX_CLIENTS 128
#define ND_READ_LIMIT (128u * 1024u)
#define ND_OUT_LIMIT (1024u * 1024u)

typedef struct nd_client nd_client_t;

typedef struct nd_server {
    lt_loop_t *loop;
    int listen_fd;
    lt_fd_t *listen_watch;
    lt_timer_t *sample_timer;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    nd_core_t core;
    nd_client_t *clients;
    size_t client_count;
    char host[64];
    uint16_t port;
} nd_server_t;

struct nd_client {
    nd_server_t *server;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    bool websocket;
    bool close_after_write;
    nd_client_t *next;
};

static void nd_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s serve [--bind HOST] [--port N] [--sample-ms N] [--history N]\n"
            "      [--include-ifaces CSV] [--exclude-ifaces CSV] [--packet-sample on|off]\n"
            "      [--packet-ifaces CSV] [--top-n N] [--config PATH]\n"
            "  %s --help\n",
            program, program);
}

static const char *nd_arg_value(int argc, char **argv, int *index, const char *name)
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

static int nd_parse_u16(const char *text, uint16_t *out)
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

static int nd_parse_u32(const char *text, uint32_t min_value, uint32_t max_value, uint32_t *out)
{
    char *end = NULL;
    unsigned long value;

    if (text == NULL || out == NULL) {
        return -EINVAL;
    }
    value = strtoul(text, &end, 10);
    if (end == text || *end != '\0' || value < min_value || value > max_value) {
        return -EINVAL;
    }
    *out = (uint32_t)value;
    return 0;
}

static bool nd_onoff(const char *text, bool fallback)
{
    if (text == NULL) {
        return fallback;
    }
    if (strcasecmp(text, "on") == 0 || strcasecmp(text, "true") == 0 ||
        strcmp(text, "1") == 0 || strcasecmp(text, "yes") == 0) {
        return true;
    }
    if (strcasecmp(text, "off") == 0 || strcasecmp(text, "false") == 0 ||
        strcmp(text, "0") == 0 || strcasecmp(text, "no") == 0) {
        return false;
    }
    return fallback;
}

static void nd_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
}

static void nd_apply_config_file(nd_server_t *server, const char *path)
{
    lt_config_t *config = NULL;
    const char *text = NULL;
    int value = 0;
    bool flag = false;

    if (server == NULL || path == NULL) {
        return;
    }
    if (lt_config_load(path, &config) != 0) {
        lt_log_warn("netdashd config load failed: %s", path);
        return;
    }
    if (lt_config_get_string(config, "", "bind", &text) == 0 ||
        lt_config_get_string(config, "server", "bind", &text) == 0) {
        nd_copy(server->host, sizeof(server->host), text);
    }
    if (lt_config_get_int(config, "", "port", &value) == 0 ||
        lt_config_get_int(config, "server", "port", &value) == 0) {
        if (value > 0 && value <= 65535) {
            server->port = (uint16_t)value;
        }
    }
    if (lt_config_get_int(config, "", "sample_ms", &value) == 0 ||
        lt_config_get_int(config, "metrics", "sample_ms", &value) == 0) {
        if (value >= 100 && value <= 60000) {
            server->core.config.sample_ms = (uint32_t)value;
        }
    }
    if (lt_config_get_int(config, "", "history_seconds", &value) == 0 ||
        lt_config_get_int(config, "metrics", "history_seconds", &value) == 0 ||
        lt_config_get_int(config, "", "history", &value) == 0) {
        if (value >= 10 && value <= 86400) {
            server->core.config.history_seconds = (uint32_t)value;
        }
    }
    if (lt_config_get_string(config, "", "include_ifaces", &text) == 0 ||
        lt_config_get_string(config, "metrics", "include_ifaces", &text) == 0) {
        nd_copy(server->core.config.include_ifaces, sizeof(server->core.config.include_ifaces), text);
    }
    if (lt_config_get_string(config, "", "exclude_ifaces", &text) == 0 ||
        lt_config_get_string(config, "metrics", "exclude_ifaces", &text) == 0) {
        nd_copy(server->core.config.exclude_ifaces, sizeof(server->core.config.exclude_ifaces), text);
    }
    if (lt_config_get_bool(config, "", "packet_sample", &flag) == 0 ||
        lt_config_get_bool(config, "packet", "packet_sample", &flag) == 0 ||
        lt_config_get_bool(config, "packet", "enabled", &flag) == 0) {
        server->core.config.packet_sample = flag;
    }
    if (lt_config_get_string(config, "", "packet_ifaces", &text) == 0 ||
        lt_config_get_string(config, "packet", "ifaces", &text) == 0) {
        nd_copy(server->core.config.packet_ifaces, sizeof(server->core.config.packet_ifaces), text);
    }
    if (lt_config_get_int(config, "", "top_n", &value) == 0 ||
        lt_config_get_int(config, "metrics", "top_n", &value) == 0) {
        if (value > 0 && value <= 32) {
            server->core.config.top_n = (uint32_t)value;
        }
    }
    lt_config_free(config);
}

static void nd_client_refresh(nd_client_t *client)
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

static void nd_client_destroy(nd_client_t *client)
{
    nd_client_t **cursor;
    nd_server_t *server;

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
    lt_fd_free(client->watch);
    if (client->fd >= 0) {
        close(client->fd);
    }
    lt_buf_free(client->in);
    lt_buf_free(client->out);
    free(client);
}

static int nd_send_error(nd_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static int nd_send_json(nd_client_t *client, int status, lt_buf_t *json)
{
    int rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8",
                                          (uint64_t)lt_buf_size(json), "Cache-Control: no-store\r\n");

    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static int nd_read_file_all(const char *path, lt_buf_t *out)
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

static int nd_send_static(nd_client_t *client, const lt_http_request_t *request)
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
        lt_path_join_under_root(ND_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return nd_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(8192u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = nd_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return nd_send_error(client, 404, "file not found");
    }
    rc = lt_http_append_response_head(client->out, 200, lt_path_mime_type(path),
                                      (uint64_t)lt_buf_size(body), "Cache-Control: no-store\r\n");
    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    lt_buf_free(body);
    return rc;
}

static int nd_send_health(nd_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(1024u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "name", "netdashd", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "version", ND_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "interfaces", (int64_t)client->server->core.iface_count, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "sample_ms", client->server->core.config.sample_ms, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json,
        ",\"capabilities\":[\"interfaces\",\"rates\",\"history\",\"protocol-stack\","
        "\"connections\",\"processes\",\"conntrack\",\"softnet\",\"packet-sample\"]}");
    if (rc == 0) {
        rc = nd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int nd_send_core_json(nd_client_t *client,
                             int (*build)(const nd_core_t *, lt_buf_t *))
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(65536u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = build(&client->server->core, json);
    if (rc == 0) {
        rc = nd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    if (rc == -ENOENT) {
        return nd_send_error(client, 404, "not found");
    }
    return rc;
}

static int nd_send_snapshot(nd_client_t *client)
{
    return nd_send_core_json(client, nd_core_snapshot_json);
}

static int nd_send_interfaces(nd_client_t *client)
{
    return nd_send_core_json(client, nd_core_interfaces_json);
}

static int nd_send_conntrack(nd_client_t *client)
{
    return nd_send_core_json(client, nd_core_conntrack_json);
}

static int nd_send_packet_sample(nd_client_t *client)
{
    return nd_send_core_json(client, nd_core_packet_sample_json);
}

static int nd_send_connections(nd_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(4096u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = nd_core_connections_json(json);
    if (rc == 0) {
        rc = nd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int nd_send_processes(nd_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(8192u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = nd_core_processes_json(client->server->core.config.top_n, json);
    if (rc == 0) {
        rc = nd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int nd_send_interface(nd_client_t *client, const char *name)
{
    lt_buf_t *json = NULL;
    char decoded[ND_MAX_NAME];
    int rc;

    if (lt_http_url_decode(name, decoded, sizeof(decoded)) != 0) {
        return nd_send_error(client, 400, "bad interface name");
    }
    rc = lt_buf_new(8192u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = nd_core_interface_json(&client->server->core, decoded, json);
    if (rc == -ENOENT) {
        lt_buf_free(json);
        return nd_send_error(client, 404, "interface not found");
    }
    if (rc == 0) {
        rc = nd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int nd_send_history(nd_client_t *client, const lt_http_request_t *request)
{
    char iface[ND_MAX_NAME];
    char metric[64] = "rx_bps";
    char seconds_text[32] = "";
    uint32_t seconds = 0u;
    lt_buf_t *json = NULL;
    int rc;

    if (lt_http_query_get(request->query, "iface", iface, sizeof(iface)) != 0) {
        return nd_send_error(client, 400, "missing iface");
    }
    (void)lt_http_query_get(request->query, "metric", metric, sizeof(metric));
    if (lt_http_query_get(request->query, "seconds", seconds_text, sizeof(seconds_text)) == 0) {
        (void)nd_parse_u32(seconds_text, 1u, 86400u, &seconds);
    }
    rc = lt_buf_new(65536u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = nd_core_history_json(&client->server->core, iface, metric, seconds, json);
    if (rc == -ENOENT) {
        lt_buf_free(json);
        return nd_send_error(client, 404, "interface not found");
    }
    if (rc == -EINVAL) {
        lt_buf_free(json);
        return nd_send_error(client, 400, "bad metric");
    }
    if (rc == 0) {
        rc = nd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int nd_upgrade_ws(nd_client_t *client, const lt_http_request_t *request)
{
    const char *key = lt_http_get_header(request, "Sec-WebSocket-Key");

    if (key == NULL) {
        return nd_send_error(client, 400, "missing websocket key");
    }
    client->websocket = true;
    client->close_after_write = false;
    if (lt_ws_append_handshake_response(client->out, key) != 0) {
        return -ENOMEM;
    }
    return 0;
}

static int nd_handle_request(nd_client_t *client, const lt_http_request_t *request)
{
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return nd_send_health(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/snapshot") == 0) {
        return nd_send_snapshot(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/interfaces") == 0) {
        return nd_send_interfaces(client);
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/api/interfaces/", 16u) == 0) {
        return nd_send_interface(client, request->path + 16u);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/history") == 0) {
        return nd_send_history(client, request);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/connections") == 0) {
        return nd_send_connections(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/processes") == 0) {
        return nd_send_processes(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/conntrack") == 0) {
        return nd_send_conntrack(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/packet-sample") == 0) {
        return nd_send_packet_sample(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/ws/metrics") == 0) {
        return nd_upgrade_ws(client, request);
    }
    if (strcmp(request->method, "GET") == 0) {
        return nd_send_static(client, request);
    }
    return nd_send_error(client, 405, "method not allowed");
}

static void nd_ws_send_error(nd_client_t *client, const char *message)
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

static void nd_ws_send_snapshot(nd_client_t *client, const char *event)
{
    lt_buf_t *json = NULL;
    int rc;

    if (client == NULL || lt_buf_size(client->out) > ND_OUT_LIMIT / 2u) {
        return;
    }
    if (lt_buf_new(65536u, &json) != 0) {
        return;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "event", event, false);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"snapshot\":");
    rc = rc != 0 ? rc : nd_core_snapshot_json(&client->server->core, json);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        (void)lt_ws_append_text(client->out, lt_buf_data(json));
        nd_client_refresh(client);
    }
    lt_buf_free(json);
}

static void nd_ws_send_pong(nd_client_t *client)
{
    lt_buf_t *json = NULL;

    if (lt_buf_new(128u, &json) == 0) {
        (void)lt_buf_append_cstr(json, "{");
        (void)lt_json_append_key_string(json, "event", "pong", false);
        (void)lt_json_append_key_int(json, "server_time_ms", lt_time_wall_ms(), true);
        (void)lt_buf_append_cstr(json, "}");
        (void)lt_ws_append_text(client->out, lt_buf_data(json));
        lt_buf_free(json);
    }
}

static void nd_handle_ws_text(nd_client_t *client, const char *text)
{
    char event[64] = "";

    if (lt_json_get_string(text, "event", event, sizeof(event)) != 0) {
        return;
    }
    if (strcmp(event, "hello") == 0 || strcmp(event, "set_filter") == 0 || strcmp(event, "set_view") == 0) {
        nd_ws_send_snapshot(client, "snapshot");
    } else if (strcmp(event, "ping") == 0) {
        nd_ws_send_pong(client);
    } else {
        nd_ws_send_error(client, "unknown event");
    }
}

static int nd_process_ws(nd_client_t *client)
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
                nd_handle_ws_text(client, payload);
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

static int nd_process_http(nd_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in), &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return nd_send_error(client, 400, "bad request");
    }
    rc = nd_handle_request(client, &request);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static void nd_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    nd_client_t *client = (nd_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        nd_client_destroy(client);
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
                nd_client_destroy(client);
                return;
            }
            if (n == 0) {
                nd_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > ND_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                nd_client_destroy(client);
                return;
            }
        }
        if (client->websocket) {
            if (nd_process_ws(client) != 0) {
                nd_client_destroy(client);
                return;
            }
        } else if (nd_process_http(client) != 0) {
            nd_client_destroy(client);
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
                nd_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && client->close_after_write) {
            nd_client_destroy(client);
            return;
        }
    }
    if (lt_buf_size(client->out) > ND_OUT_LIMIT) {
        nd_client_destroy(client);
        return;
    }
    nd_client_refresh(client);
}

static void nd_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    nd_server_t *server = (nd_server_t *)user_data;

    (void)loop;
    (void)watch;
    (void)events;
    for (;;) {
        nd_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= ND_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (nd_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->fd = client_fd;
        if (lt_buf_new(4096u, &client->in) != 0 ||
            lt_buf_new(4096u, &client->out) != 0 ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, nd_client_cb, client, &client->watch) != 0) {
            nd_client_destroy(client);
            continue;
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
    }
}

static void nd_broadcast_snapshot(nd_server_t *server, const char *event)
{
    nd_client_t *client;

    for (client = server->clients; client != NULL; client = client->next) {
        if (client->websocket) {
            nd_ws_send_snapshot(client, event);
        }
    }
}

static void nd_sample_cb(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    nd_server_t *server = (nd_server_t *)user_data;
    int rc;

    (void)loop;
    (void)timer;
    rc = nd_core_sample(&server->core);
    if (rc != 0) {
        lt_log_warn("netdashd sample failed: %s", lt_strerror(rc));
        return;
    }
    nd_broadcast_snapshot(server, "snapshot");
}

static int nd_server_start(nd_server_t *server)
{
    int rc;

    rc = lt_loop_new(&server->loop);
    if (rc != 0) {
        return rc;
    }
    rc = nd_core_sample(&server->core);
    if (rc != 0) {
        lt_log_warn("netdashd initial sample failed: %s", lt_strerror(rc));
    }
    rc = lt_tcp_listen(server->host, server->port, 128, &server->listen_fd);
    if (rc != 0) {
        lt_log_error("netdashd listen failed on %s:%u: %s", server->host, (unsigned)server->port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->listen_fd, LT_FD_READABLE, nd_accept_cb, server, &server->listen_watch);
    rc = rc != 0 ? rc : lt_timer_new(server->loop, server->core.config.sample_ms,
                                     server->core.config.sample_ms, nd_sample_cb, server,
                                     &server->sample_timer);
    if (rc != 0) {
        return rc;
    }
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    lt_log_info("netdashd listening on http://%s:%u", server->host, (unsigned)server->port);
    return lt_loop_run(server->loop);
}

static void nd_server_cleanup(nd_server_t *server)
{
    while (server->clients != NULL) {
        nd_client_destroy(server->clients);
    }
    lt_timer_free(server->sample_timer);
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->listen_watch);
    if (server->listen_fd >= 0) {
        close(server->listen_fd);
    }
    lt_loop_free(server->loop);
    nd_core_free(&server->core);
}

int main(int argc, char **argv)
{
    nd_server_t server;
    nd_config_t config;
    const char *config_path = NULL;
    int i;
    bool help = false;
    int rc;

    memset(&server, 0, sizeof(server));
    server.listen_fd = -1;
    nd_config_defaults(&config);
    rc = nd_core_init(&server.core, &config);
    if (rc != 0) {
        return 1;
    }
    nd_copy(server.host, sizeof(server.host), "127.0.0.1");
    server.port = 8088u;

    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        nd_usage(stdout, argv[0]);
        nd_core_free(&server.core);
        return 0;
    }
    if (argc < 2 || strcmp(argv[1], "serve") != 0) {
        nd_usage(stderr, argv[0]);
        nd_core_free(&server.core);
        return 1;
    }
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = nd_arg_value(argc, argv, &i, "--config")) != NULL) {
            config_path = value;
        }
    }
    if (config_path != NULL) {
        nd_apply_config_file(&server, config_path);
    }
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = nd_arg_value(argc, argv, &i, "--bind")) != NULL) {
            nd_copy(server.host, sizeof(server.host), value);
        } else if ((value = nd_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (nd_parse_u16(value, &server.port) != 0) {
                nd_usage(stderr, argv[0]);
                nd_core_free(&server.core);
                return 1;
            }
        } else if ((value = nd_arg_value(argc, argv, &i, "--sample-ms")) != NULL) {
            if (nd_parse_u32(value, 100u, 60000u, &server.core.config.sample_ms) != 0) {
                nd_usage(stderr, argv[0]);
                nd_core_free(&server.core);
                return 1;
            }
        } else if ((value = nd_arg_value(argc, argv, &i, "--history")) != NULL) {
            if (nd_parse_u32(value, 10u, 86400u, &server.core.config.history_seconds) != 0) {
                nd_usage(stderr, argv[0]);
                nd_core_free(&server.core);
                return 1;
            }
        } else if ((value = nd_arg_value(argc, argv, &i, "--include-ifaces")) != NULL) {
            nd_copy(server.core.config.include_ifaces, sizeof(server.core.config.include_ifaces), value);
        } else if ((value = nd_arg_value(argc, argv, &i, "--exclude-ifaces")) != NULL) {
            nd_copy(server.core.config.exclude_ifaces, sizeof(server.core.config.exclude_ifaces), value);
        } else if ((value = nd_arg_value(argc, argv, &i, "--packet-sample")) != NULL) {
            server.core.config.packet_sample = nd_onoff(value, server.core.config.packet_sample);
        } else if ((value = nd_arg_value(argc, argv, &i, "--packet-ifaces")) != NULL) {
            nd_copy(server.core.config.packet_ifaces, sizeof(server.core.config.packet_ifaces), value);
        } else if ((value = nd_arg_value(argc, argv, &i, "--top-n")) != NULL) {
            if (nd_parse_u32(value, 1u, 32u, &server.core.config.top_n) != 0) {
                nd_usage(stderr, argv[0]);
                nd_core_free(&server.core);
                return 1;
            }
        } else if (strcmp(argv[i], "--help") == 0) {
            help = true;
        } else if (strcmp(argv[i], "--config") == 0 || strncmp(argv[i], "--config=", 9u) == 0) {
            if (strcmp(argv[i], "--config") == 0) {
                i++;
            }
        } else {
            nd_usage(stderr, argv[0]);
            nd_core_free(&server.core);
            return 1;
        }
    }
    if (help) {
        nd_usage(stdout, argv[0]);
        nd_core_free(&server.core);
        return 0;
    }
    rc = nd_server_start(&server);
    nd_server_cleanup(&server);
    return rc == 0 ? 0 : 1;
}
