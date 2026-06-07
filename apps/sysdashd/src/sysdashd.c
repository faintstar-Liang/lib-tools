#include "sd_core.h"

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

#ifndef SD_WEB_ROOT
#define SD_WEB_ROOT "apps/sysdashd/web"
#endif

#define SD_MAX_CLIENTS 128
#define SD_READ_LIMIT (256u * 1024u)
#define SD_OUT_LIMIT (1024u * 1024u)

typedef struct sd_client sd_client_t;

typedef struct sd_server {
    lt_loop_t *loop;
    int listen_fd;
    lt_fd_t *listen_watch;
    lt_timer_t *sample_timer;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    sd_core_t core;
    sd_client_t *clients;
    size_t client_count;
    char host[64];
    uint16_t port;
    char token[65];
    bool token_enabled;
    bool token_explicit;
} sd_server_t;

struct sd_client {
    sd_server_t *server;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    bool websocket;
    bool close_after_write;
    sd_client_t *next;
};

static void sd_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s serve [--bind HOST] [--port N] [--sample-ms N] [--history N] [--top-n N] [--token off|auto|TOKEN] [--config PATH]\n"
            "  %s snapshot [--json]\n"
            "  %s top [--sort cpu|mem|io|fd] [--limit N] [--interval N]\n"
            "  %s ps --pid PID [--json]\n"
            "  %s metrics\n"
            "  %s --help\n",
            program, program, program, program, program, program);
}

static void sd_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst != NULL && dst_size > 0u) {
        (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
    }
}

static const char *sd_arg_value(int argc, char **argv, int *index, const char *name)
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

static int sd_parse_u16(const char *text, uint16_t *out)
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

static int sd_parse_u32(const char *text, uint32_t min_value, uint32_t max_value, uint32_t *out)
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

static int sd_parse_pid(const char *text, int *out)
{
    char *end = NULL;
    long value;

    if (text == NULL || out == NULL) {
        return -EINVAL;
    }
    value = strtol(text, &end, 10);
    if (end == text || *end != '\0' || value <= 0 || value > 4194304L) {
        return -EINVAL;
    }
    *out = (int)value;
    return 0;
}

static int sd_apply_token(sd_server_t *server, const char *value)
{
    if (server == NULL || value == NULL) {
        return -EINVAL;
    }
    if (strcmp(value, "off") == 0) {
        server->token_enabled = false;
        server->token[0] = '\0';
    } else if (strcmp(value, "auto") == 0) {
        server->token_enabled = true;
        if (lt_random_hex(server->token, sizeof(server->token), 16u) != 0) {
            return -EIO;
        }
        printf("sysdashd admin token: %s\n", server->token);
    } else {
        server->token_enabled = true;
        sd_copy(server->token, sizeof(server->token), value);
    }
    server->token_explicit = true;
    return 0;
}

static bool sd_non_loopback_bind(const char *host)
{
    return host != NULL &&
        strcmp(host, "127.0.0.1") != 0 &&
        strcmp(host, "localhost") != 0 &&
        strcmp(host, "::1") != 0;
}

static void sd_apply_config_file(sd_server_t *server, const char *path)
{
    lt_config_t *config = NULL;
    const char *text = NULL;
    int value = 0;

    if (server == NULL || path == NULL) {
        return;
    }
    if (lt_config_load(path, &config) != 0) {
        lt_log_warn("sysdashd config load failed: %s", path);
        return;
    }
    if (lt_config_get_string(config, "", "bind", &text) == 0 ||
        lt_config_get_string(config, "server", "bind", &text) == 0) {
        sd_copy(server->host, sizeof(server->host), text);
    }
    if (lt_config_get_int(config, "", "port", &value) == 0 ||
        lt_config_get_int(config, "server", "port", &value) == 0) {
        if (value > 0 && value <= 65535) {
            server->port = (uint16_t)value;
        }
    }
    if (lt_config_get_string(config, "", "token", &text) == 0 ||
        lt_config_get_string(config, "server", "token", &text) == 0) {
        (void)sd_apply_token(server, text);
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
    if (lt_config_get_int(config, "", "top_n", &value) == 0 ||
        lt_config_get_int(config, "metrics", "top_n", &value) == 0) {
        if (value > 0 && value <= 100) {
            server->core.config.top_n = (uint32_t)value;
        }
    }
    if (lt_config_get_string(config, "metrics", "include_disks", &text) == 0) {
        sd_copy(server->core.config.include_disks, sizeof(server->core.config.include_disks), text);
    }
    if (lt_config_get_string(config, "metrics", "exclude_disks", &text) == 0) {
        sd_copy(server->core.config.exclude_disks, sizeof(server->core.config.exclude_disks), text);
    }
    if (lt_config_get_string(config, "metrics", "include_mounts", &text) == 0) {
        sd_copy(server->core.config.include_mounts, sizeof(server->core.config.include_mounts), text);
    }
    if (lt_config_get_string(config, "metrics", "exclude_mounts", &text) == 0) {
        sd_copy(server->core.config.exclude_mounts, sizeof(server->core.config.exclude_mounts), text);
    }
    if (lt_config_get_string(config, "metrics", "include_processes", &text) == 0) {
        sd_copy(server->core.config.include_processes, sizeof(server->core.config.include_processes), text);
    }
    if (lt_config_get_string(config, "metrics", "exclude_processes", &text) == 0) {
        sd_copy(server->core.config.exclude_processes, sizeof(server->core.config.exclude_processes), text);
    }
    lt_config_free(config);
}

static void sd_client_refresh(sd_client_t *client)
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

static void sd_client_destroy(sd_client_t *client)
{
    sd_client_t **cursor;
    sd_server_t *server;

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

static int sd_send_error(sd_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static int sd_send_body(sd_client_t *client, int status, const char *content_type,
                        lt_buf_t *body, const char *extra_headers)
{
    int rc = lt_http_append_response_head(client->out, status, content_type,
                                          (uint64_t)lt_buf_size(body), extra_headers);

    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    return rc;
}

static int sd_send_json(sd_client_t *client, int status, lt_buf_t *json)
{
    return sd_send_body(client, status, "application/json; charset=utf-8", json, "Cache-Control: no-store\r\n");
}

static bool sd_request_authorized(sd_client_t *client, const lt_http_request_t *request)
{
    char token[128];
    const char *header;

    if (!client->server->token_enabled) {
        return true;
    }
    header = lt_http_get_header(request, "X-Sysdashd-Token");
    if (header != NULL && strcmp(header, client->server->token) == 0) {
        return true;
    }
    return lt_http_query_get(request->query, "token", token, sizeof(token)) == 0 &&
           strcmp(token, client->server->token) == 0;
}

static int sd_read_file_all(const char *path, lt_buf_t *out)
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

static int sd_send_static(sd_client_t *client, const lt_http_request_t *request)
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
        lt_path_join_under_root(SD_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return sd_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(8192u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = sd_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return sd_send_error(client, 404, "file not found");
    }
    rc = lt_http_append_response_head(client->out, 200, lt_path_mime_type(path),
                                      (uint64_t)lt_buf_size(body), "Cache-Control: no-store\r\n");
    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    lt_buf_free(body);
    return rc;
}

static int sd_send_core_json(sd_client_t *client, int (*builder)(const sd_core_t *, lt_buf_t *))
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(131072u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = builder(&client->server->core, json);
    if (rc == 0) {
        rc = sd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int sd_send_health(sd_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(1024u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "name", "sysdashd", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "version", SD_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "sample_ms", client->server->core.config.sample_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "history_seconds", client->server->core.config.history_seconds, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "processes", (int64_t)client->server->core.proc_count, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "token_enabled", client->server->token_enabled, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json,
        ",\"capabilities\":[\"cpu\",\"load\",\"memory\",\"swap\",\"psi\",\"disk-io\","
        "\"filesystems\",\"processes\",\"cgroups\",\"sensors\",\"network-summary\","
        "\"alerts\",\"history\",\"prometheus\",\"websocket\"]}");
    if (rc == 0) {
        rc = sd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int sd_send_processes(sd_client_t *client, const lt_http_request_t *request)
{
    char sort_text[32] = "cpu";
    char limit_text[32] = "";
    lt_proc_sort_t sort;
    uint32_t limit = client->server->core.config.top_n;
    lt_buf_t *json = NULL;
    int rc;

    (void)lt_http_query_get(request->query, "sort", sort_text, sizeof(sort_text));
    sort = lt_proc_parse_sort(sort_text);
    if (lt_http_query_get(request->query, "limit", limit_text, sizeof(limit_text)) == 0) {
        (void)sd_parse_u32(limit_text, 1u, SD_MAX_PROCS, &limit);
    }
    rc = lt_buf_new(131072u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = sd_core_processes_json(&client->server->core, sort, limit, json);
    if (rc == 0) {
        rc = sd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int sd_send_process(sd_client_t *client, const char *pid_text)
{
    lt_buf_t *json = NULL;
    int pid = 0;
    int rc;

    if (sd_parse_pid(pid_text, &pid) != 0) {
        return sd_send_error(client, 400, "bad pid");
    }
    rc = lt_buf_new(8192u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = sd_core_process_json(&client->server->core, pid, json);
    if (rc == -ENOENT) {
        lt_buf_free(json);
        return sd_send_error(client, 404, "process not found");
    }
    if (rc == 0) {
        rc = sd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int sd_send_history(sd_client_t *client, const lt_http_request_t *request)
{
    char metric[64] = "cpu_pct";
    char resource[128] = "";
    char seconds_text[32] = "";
    uint32_t seconds = 0u;
    lt_buf_t *json = NULL;
    int rc;

    (void)lt_http_query_get(request->query, "metric", metric, sizeof(metric));
    (void)lt_http_query_get(request->query, "resource", resource, sizeof(resource));
    if (lt_http_query_get(request->query, "seconds", seconds_text, sizeof(seconds_text)) == 0) {
        (void)sd_parse_u32(seconds_text, 1u, 86400u, &seconds);
    }
    rc = lt_buf_new(131072u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = sd_core_history_json(&client->server->core, metric, resource, seconds, json);
    if (rc == -ENOENT) {
        lt_buf_free(json);
        return sd_send_error(client, 404, "resource not found");
    }
    if (rc == -EINVAL) {
        lt_buf_free(json);
        return sd_send_error(client, 400, "bad metric");
    }
    if (rc == 0) {
        rc = sd_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int sd_send_metrics(sd_client_t *client)
{
    lt_buf_t *body = NULL;
    int rc = lt_buf_new(65536u, &body);

    if (rc != 0) {
        return rc;
    }
    rc = sd_core_metrics_text(&client->server->core, body);
    if (rc == 0) {
        rc = sd_send_body(client, 200, "text/plain; version=0.0.4; charset=utf-8", body,
                          "Cache-Control: no-store\r\n");
    }
    lt_buf_free(body);
    return rc;
}

static int sd_upgrade_ws(sd_client_t *client, const lt_http_request_t *request)
{
    const char *key = lt_http_get_header(request, "Sec-WebSocket-Key");

    if (key == NULL) {
        return sd_send_error(client, 400, "missing websocket key");
    }
    client->websocket = true;
    client->close_after_write = false;
    if (lt_ws_append_handshake_response(client->out, key) != 0) {
        return -ENOMEM;
    }
    return 0;
}

static int sd_handle_request(sd_client_t *client, const lt_http_request_t *request)
{
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return sd_send_health(client);
    }
    if ((strncmp(request->path, "/api/", 5u) == 0 || strcmp(request->path, "/metrics") == 0 ||
         strcmp(request->path, "/ws/metrics") == 0) &&
        !sd_request_authorized(client, request)) {
        return sd_send_error(client, 403, "forbidden");
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/snapshot") == 0) {
        return sd_send_core_json(client, sd_core_snapshot_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/cpu") == 0) {
        return sd_send_core_json(client, sd_core_cpu_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/memory") == 0) {
        return sd_send_core_json(client, sd_core_memory_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/disks") == 0) {
        return sd_send_core_json(client, sd_core_disks_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/filesystems") == 0) {
        return sd_send_core_json(client, sd_core_filesystems_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/processes") == 0) {
        return sd_send_processes(client, request);
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/api/processes/", 15u) == 0) {
        return sd_send_process(client, request->path + 15u);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/cgroups") == 0) {
        return sd_send_core_json(client, sd_core_cgroups_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/sensors") == 0) {
        return sd_send_core_json(client, sd_core_sensors_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/pressure") == 0) {
        return sd_send_core_json(client, sd_core_pressure_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/alerts") == 0) {
        return sd_send_core_json(client, sd_core_alerts_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/history") == 0) {
        return sd_send_history(client, request);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/metrics") == 0) {
        return sd_send_metrics(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/ws/metrics") == 0) {
        return sd_upgrade_ws(client, request);
    }
    if (strcmp(request->method, "GET") == 0) {
        return sd_send_static(client, request);
    }
    return sd_send_error(client, 405, "method not allowed");
}

static void sd_ws_send_error(sd_client_t *client, const char *message)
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

static void sd_ws_send_snapshot(sd_client_t *client, const char *event)
{
    lt_buf_t *json = NULL;
    int rc;

    if (client == NULL || lt_buf_size(client->out) > SD_OUT_LIMIT / 2u) {
        return;
    }
    if (lt_buf_new(131072u, &json) != 0) {
        return;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "event", event, false);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"snapshot\":");
    rc = rc != 0 ? rc : sd_core_snapshot_json(&client->server->core, json);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        (void)lt_ws_append_text(client->out, lt_buf_data(json));
        sd_client_refresh(client);
    }
    lt_buf_free(json);
}

static void sd_ws_send_pong(sd_client_t *client)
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

static void sd_handle_ws_text(sd_client_t *client, const char *text)
{
    char event[64] = "";

    if (lt_json_get_string(text, "event", event, sizeof(event)) != 0) {
        return;
    }
    if (strcmp(event, "hello") == 0 || strcmp(event, "set_filter") == 0 ||
        strcmp(event, "set_view") == 0) {
        sd_ws_send_snapshot(client, "snapshot");
    } else if (strcmp(event, "ping") == 0) {
        sd_ws_send_pong(client);
    } else {
        sd_ws_send_error(client, "unknown event");
    }
}

static int sd_process_ws(sd_client_t *client)
{
    while (lt_buf_size(client->in) > 0u) {
        lt_ws_frame_t frame;
        size_t consumed = 0u;
        char payload[8192];
        int rc = lt_ws_parse_frame((const unsigned char *)lt_buf_data(client->in),
                                   lt_buf_size(client->in), &frame, &consumed);
        if (rc == -EAGAIN) {
            return 0;
        }
        if (rc != 0 || frame.payload_len >= sizeof(payload)) {
            return -EINVAL;
        }
        if (frame.opcode == LT_WS_TEXT) {
            rc = lt_ws_unmask_payload(&frame, (const unsigned char *)lt_buf_data(client->in),
                                      payload, sizeof(payload));
            if (rc == 0) {
                sd_handle_ws_text(client, payload);
            }
        } else if (frame.opcode == LT_WS_PING) {
            rc = lt_ws_unmask_payload(&frame, (const unsigned char *)lt_buf_data(client->in),
                                      payload, sizeof(payload));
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

static int sd_process_http(sd_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in),
                                   &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return sd_send_error(client, 400, "bad request");
    }
    rc = sd_handle_request(client, &request);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static void sd_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    sd_client_t *client = (sd_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        sd_client_destroy(client);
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
                sd_client_destroy(client);
                return;
            }
            if (n == 0) {
                sd_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > SD_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                sd_client_destroy(client);
                return;
            }
        }
        if (client->websocket) {
            if (sd_process_ws(client) != 0) {
                sd_client_destroy(client);
                return;
            }
        } else if (sd_process_http(client) != 0) {
            sd_client_destroy(client);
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
                sd_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && client->close_after_write) {
            sd_client_destroy(client);
            return;
        }
    }
    if (lt_buf_size(client->out) > SD_OUT_LIMIT) {
        sd_client_destroy(client);
        return;
    }
    sd_client_refresh(client);
}

static void sd_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    sd_server_t *server = (sd_server_t *)user_data;

    (void)loop;
    (void)watch;
    (void)events;
    for (;;) {
        sd_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= SD_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (sd_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->fd = client_fd;
        if (lt_buf_new(4096u, &client->in) != 0 ||
            lt_buf_new(4096u, &client->out) != 0 ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, sd_client_cb, client, &client->watch) != 0) {
            sd_client_destroy(client);
            continue;
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
    }
}

static void sd_broadcast_snapshot(sd_server_t *server, const char *event)
{
    sd_client_t *client;

    for (client = server->clients; client != NULL; client = client->next) {
        if (client->websocket) {
            sd_ws_send_snapshot(client, event);
        }
    }
}

static void sd_sample_cb(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    sd_server_t *server = (sd_server_t *)user_data;
    int rc;

    (void)loop;
    (void)timer;
    rc = sd_core_sample(&server->core);
    if (rc != 0) {
        lt_log_warn("sysdashd sample failed: %s", lt_strerror(rc));
        return;
    }
    sd_broadcast_snapshot(server, "snapshot");
}

static int sd_server_start(sd_server_t *server)
{
    int rc;

    rc = lt_loop_new(&server->loop);
    if (rc != 0) {
        return rc;
    }
    rc = sd_core_sample(&server->core);
    if (rc != 0) {
        lt_log_warn("sysdashd initial sample failed: %s", lt_strerror(rc));
    }
    rc = lt_tcp_listen(server->host, server->port, 128, &server->listen_fd);
    if (rc != 0) {
        lt_log_error("sysdashd listen failed on %s:%u: %s", server->host, (unsigned)server->port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->listen_fd, LT_FD_READABLE, sd_accept_cb, server, &server->listen_watch);
    rc = rc != 0 ? rc : lt_timer_new(server->loop, server->core.config.sample_ms,
                                     server->core.config.sample_ms, sd_sample_cb, server,
                                     &server->sample_timer);
    if (rc != 0) {
        return rc;
    }
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    lt_log_info("sysdashd listening on http://%s:%u", server->host, (unsigned)server->port);
    if (server->token_enabled) {
        lt_log_info("sysdashd token authentication is enabled");
    }
    return lt_loop_run(server->loop);
}

static void sd_server_cleanup(sd_server_t *server)
{
    while (server->clients != NULL) {
        sd_client_destroy(server->clients);
    }
    lt_timer_free(server->sample_timer);
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->listen_watch);
    if (server->listen_fd >= 0) {
        close(server->listen_fd);
    }
    lt_loop_free(server->loop);
    sd_core_free(&server->core);
}

static int sd_print_core_json(int (*builder)(const sd_core_t *, lt_buf_t *))
{
    sd_config_t config;
    sd_core_t core;
    lt_buf_t *json = NULL;
    int rc;

    sd_config_defaults(&config);
    rc = sd_core_init(&core, &config);
    rc = rc != 0 ? rc : sd_core_sample(&core);
    rc = rc != 0 ? rc : lt_buf_new(131072u, &json);
    rc = rc != 0 ? rc : builder(&core, json);
    if (rc == 0) {
        printf("%s\n", lt_buf_data(json));
    }
    lt_buf_free(json);
    sd_core_free(&core);
    return rc;
}

static int sd_cli_snapshot(int argc, char **argv)
{
    int i;

    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") != 0) {
            return -EINVAL;
        }
    }
    return sd_print_core_json(sd_core_snapshot_json);
}

static int sd_cli_metrics(void)
{
    sd_config_t config;
    sd_core_t core;
    lt_buf_t *body = NULL;
    int rc;

    sd_config_defaults(&config);
    rc = sd_core_init(&core, &config);
    rc = rc != 0 ? rc : sd_core_sample(&core);
    rc = rc != 0 ? rc : lt_buf_new(65536u, &body);
    rc = rc != 0 ? rc : sd_core_metrics_text(&core, body);
    if (rc == 0) {
        printf("%s", lt_buf_data(body));
    }
    lt_buf_free(body);
    sd_core_free(&core);
    return rc;
}

static int sd_cli_ps(int argc, char **argv)
{
    sd_config_t config;
    sd_core_t core;
    lt_buf_t *json = NULL;
    int pid = 0;
    int i;
    int rc;

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = sd_arg_value(argc, argv, &i, "--pid")) != NULL) {
            if (sd_parse_pid(value, &pid) != 0) {
                return -EINVAL;
            }
        } else if (strcmp(argv[i], "--json") == 0) {
            continue;
        } else {
            return -EINVAL;
        }
    }
    if (pid <= 0) {
        return -EINVAL;
    }
    sd_config_defaults(&config);
    rc = sd_core_init(&core, &config);
    rc = rc != 0 ? rc : sd_core_sample(&core);
    rc = rc != 0 ? rc : lt_buf_new(8192u, &json);
    rc = rc != 0 ? rc : sd_core_process_json(&core, pid, json);
    if (rc == 0) {
        printf("%s\n", lt_buf_data(json));
    }
    lt_buf_free(json);
    sd_core_free(&core);
    return rc;
}

static int sd_cli_top(int argc, char **argv)
{
    sd_config_t config;
    sd_core_t core;
    lt_buf_t *json = NULL;
    lt_proc_sort_t sort = LT_PROC_SORT_CPU;
    uint32_t limit = 20u;
    uint32_t interval = 1000u;
    int i;
    int rc;

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = sd_arg_value(argc, argv, &i, "--sort")) != NULL) {
            sort = lt_proc_parse_sort(value);
        } else if ((value = sd_arg_value(argc, argv, &i, "--limit")) != NULL) {
            if (sd_parse_u32(value, 1u, SD_MAX_PROCS, &limit) != 0) {
                return -EINVAL;
            }
        } else if ((value = sd_arg_value(argc, argv, &i, "--interval")) != NULL) {
            if (sd_parse_u32(value, 100u, 60000u, &interval) != 0) {
                return -EINVAL;
            }
        } else {
            return -EINVAL;
        }
    }
    sd_config_defaults(&config);
    config.sample_ms = interval;
    config.top_n = limit;
    rc = sd_core_init(&core, &config);
    rc = rc != 0 ? rc : sd_core_sample(&core);
    if (rc == 0) {
        usleep((useconds_t)interval * 1000u);
        rc = sd_core_sample(&core);
    }
    rc = rc != 0 ? rc : lt_buf_new(131072u, &json);
    rc = rc != 0 ? rc : sd_core_processes_json(&core, sort, limit, json);
    if (rc == 0) {
        printf("%s\n", lt_buf_data(json));
    }
    lt_buf_free(json);
    sd_core_free(&core);
    return rc;
}

static int sd_run_serve(int argc, char **argv)
{
    sd_server_t server;
    sd_config_t config;
    const char *config_path = NULL;
    int i;
    int rc;

    memset(&server, 0, sizeof(server));
    server.listen_fd = -1;
    sd_config_defaults(&config);
    rc = sd_core_init(&server.core, &config);
    if (rc != 0) {
        return rc;
    }
    sd_copy(server.host, sizeof(server.host), "127.0.0.1");
    server.port = 8095u;
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = sd_arg_value(argc, argv, &i, "--config")) != NULL) {
            config_path = value;
        }
    }
    if (config_path != NULL) {
        sd_apply_config_file(&server, config_path);
    }
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = sd_arg_value(argc, argv, &i, "--bind")) != NULL) {
            sd_copy(server.host, sizeof(server.host), value);
        } else if ((value = sd_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (sd_parse_u16(value, &server.port) != 0) {
                rc = -EINVAL;
                goto out;
            }
        } else if ((value = sd_arg_value(argc, argv, &i, "--sample-ms")) != NULL) {
            if (sd_parse_u32(value, 100u, 60000u, &server.core.config.sample_ms) != 0) {
                rc = -EINVAL;
                goto out;
            }
        } else if ((value = sd_arg_value(argc, argv, &i, "--history")) != NULL) {
            if (sd_parse_u32(value, 10u, 86400u, &server.core.config.history_seconds) != 0) {
                rc = -EINVAL;
                goto out;
            }
        } else if ((value = sd_arg_value(argc, argv, &i, "--top-n")) != NULL) {
            if (sd_parse_u32(value, 1u, SD_MAX_PROCS, &server.core.config.top_n) != 0) {
                rc = -EINVAL;
                goto out;
            }
        } else if ((value = sd_arg_value(argc, argv, &i, "--token")) != NULL) {
            rc = sd_apply_token(&server, value);
            if (rc != 0) {
                goto out;
            }
        } else if (strcmp(argv[i], "--help") == 0) {
            sd_usage(stdout, argv[0]);
            rc = 0;
            goto out;
        } else if (strcmp(argv[i], "--config") == 0 || strncmp(argv[i], "--config=", 9u) == 0) {
            if (strcmp(argv[i], "--config") == 0) {
                i++;
            }
        } else {
            rc = -EINVAL;
            goto out;
        }
    }
    if (!server.token_enabled && !server.token_explicit && sd_non_loopback_bind(server.host)) {
        rc = sd_apply_token(&server, "auto");
        if (rc != 0) {
            goto out;
        }
    }
    rc = sd_server_start(&server);
out:
    sd_server_cleanup(&server);
    return rc;
}

int main(int argc, char **argv)
{
    int rc;

    if (argc < 2 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "help") == 0) {
        sd_usage(argc >= 2 ? stdout : stderr, argv[0]);
        return argc >= 2 ? 0 : 1;
    }
    if (strcmp(argv[1], "serve") == 0) {
        rc = sd_run_serve(argc, argv);
    } else if (strcmp(argv[1], "snapshot") == 0) {
        rc = sd_cli_snapshot(argc, argv);
    } else if (strcmp(argv[1], "top") == 0) {
        rc = sd_cli_top(argc, argv);
    } else if (strcmp(argv[1], "ps") == 0) {
        rc = sd_cli_ps(argc, argv);
    } else if (strcmp(argv[1], "metrics") == 0) {
        rc = sd_cli_metrics();
    } else {
        sd_usage(stderr, argv[0]);
        rc = -EINVAL;
    }
    if (rc != 0) {
        fprintf(stderr, "sysdashd: %s\n", lt_strerror(rc));
    }
    return rc == 0 ? 0 : 1;
}
