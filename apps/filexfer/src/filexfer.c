#include "fx_core.h"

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

#ifndef FX_WEB_ROOT
#define FX_WEB_ROOT "apps/filexfer/web"
#endif

#define FX_MAX_CLIENTS 128
#define FX_READ_LIMIT (2u * 1024u * 1024u)
#define FX_OUT_LIMIT (4u * 1024u * 1024u)

typedef struct fx_client fx_client_t;

typedef struct fx_server {
    lt_loop_t *loop;
    int http_fd;
    int tcp_fd;
    lt_fd_t *http_watch;
    lt_fd_t *tcp_watch;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    fx_client_t *clients;
    size_t client_count;
    fx_manager_t manager;
    char host[64];
    uint16_t port;
    uint16_t tcp_port;
} fx_server_t;

typedef enum fx_client_kind {
    FX_CLIENT_HTTP = 1,
    FX_CLIENT_TCP = 2
} fx_client_kind_t;

typedef enum fx_tcp_state {
    FX_TCP_COMMAND = 0,
    FX_TCP_RECV_PUT = 1,
    FX_TCP_SEND_FILE = 2
} fx_tcp_state_t;

struct fx_client {
    fx_server_t *server;
    fx_client_kind_t kind;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    bool close_after_write;
    int file_fd;
    uint64_t file_remaining;
    uint64_t file_total;
    uint64_t file_start;
    fx_tcp_state_t tcp_state;
    fx_upload_t *tcp_upload;
    fx_transfer_t *transfer;
    char tcp_sha[LT_SHA256_HEX_LEN];
    fx_client_t *next;
};

typedef struct fx_url {
    char host[256];
    uint16_t port;
    char path[FX_MAX_PATH];
} fx_url_t;

static void fx_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s serve --root DIR [--bind HOST] [--port N] [--tcp-port N] [--token TOKEN|auto]\n"
            "  %s list http://host:8090/ --token TOKEN [--path DIR]\n"
            "  %s push LOCAL http://host:8090/inbox/ --token TOKEN [--resume]\n"
            "  %s pull http://host:8090/files/name --output LOCAL --token TOKEN [--resume]\n"
            "  %s cancel UPLOAD_ID --server http://host:8090 --token TOKEN\n",
            program, program, program, program, program);
}

static int fx_parse_u16(const char *text, uint16_t *out)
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

static int fx_default_tcp_port(uint16_t http_port, uint16_t *out)
{
    if (out == NULL) {
        return -EINVAL;
    }
    if (http_port == 65535u) {
        return -EINVAL;
    }
    *out = (uint16_t)(http_port + 1u);
    return 0;
}

static int fx_write_all(int fd, const void *data, size_t len)
{
    const unsigned char *bytes = (const unsigned char *)data;
    size_t written = 0u;

    if (fd < 0 || (bytes == NULL && len > 0u)) {
        return -EINVAL;
    }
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

static int fx_http_status_to_error(int status)
{
    if (status >= 200 && status < 300) {
        return 0;
    }
    switch (status) {
    case 400:
        return -EINVAL;
    case 403:
        return -EACCES;
    case 404:
        return -ENOENT;
    case 409:
    case 416:
        return -ERANGE;
    default:
        return -EIO;
    }
}

static int fx_url_encode_component(const char *input, char *out, size_t out_size)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t len = 0u;

    if (input == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    while (*input != '\0') {
        unsigned char c = (unsigned char)*input++;
        bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                    c == '.' || c == '~';

        if (safe) {
            if (len + 1u >= out_size) {
                return -ENOSPC;
            }
            out[len++] = (char)c;
        } else {
            if (len + 3u >= out_size) {
                return -ENOSPC;
            }
            out[len++] = '%';
            out[len++] = hex[(c >> 4u) & 0x0fu];
            out[len++] = hex[c & 0x0fu];
        }
    }
    out[len] = '\0';
    return 0;
}

static int fx_response_header_u64(const char *headers, const char *name, uint64_t *out_value)
{
    const char *p;
    size_t name_len;

    if (headers == NULL || name == NULL || out_value == NULL) {
        return -EINVAL;
    }
    name_len = strlen(name);
    p = headers;
    while (*p != '\0') {
        const char *line_end = strstr(p, "\r\n");
        size_t line_len = line_end == NULL ? strlen(p) : (size_t)(line_end - p);

        if (line_len > name_len && strncasecmp(p, name, name_len) == 0 && p[name_len] == ':') {
            const char *value = p + name_len + 1u;
            char tmp[64];
            char *end = NULL;
            size_t value_len;
            unsigned long long parsed;

            while (value < p + line_len && (*value == ' ' || *value == '\t')) {
                value++;
            }
            value_len = (size_t)(p + line_len - value);
            if (value_len == 0u || value_len >= sizeof(tmp)) {
                return -EINVAL;
            }
            memcpy(tmp, value, value_len);
            tmp[value_len] = '\0';
            parsed = strtoull(tmp, &end, 10);
            if (end == tmp || *end != '\0') {
                return -EINVAL;
            }
            *out_value = (uint64_t)parsed;
            return 0;
        }
        if (line_end == NULL) {
            break;
        }
        p = line_end + 2u;
    }
    return -ENOENT;
}

static int fx_tcp_decode_path_arg(const char *arg, char *out, size_t out_size)
{
    if (arg == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    return lt_http_url_decode(arg, out, out_size);
}

static const char *fx_arg_value(int argc, char **argv, int *index, const char *name)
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

static const char *fx_basename(const char *path)
{
    const char *slash;

    if (path == NULL) {
        return "file";
    }
    slash = strrchr(path, '/');
    return slash == NULL || slash[1] == '\0' ? path : slash + 1u;
}

static int fx_parse_url(const char *url, fx_url_t *out)
{
    const char *p;
    const char *host_start;
    const char *host_end;
    const char *path_start;
    char port_text[16];
    size_t host_len;
    size_t port_len;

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
    host_end = p;
    host_len = (size_t)(host_end - host_start);
    if (host_len == 0u || host_len >= sizeof(out->host)) {
        return -EINVAL;
    }
    memcpy(out->host, host_start, host_len);
    out->host[host_len] = '\0';
    if (*p == ':') {
        const char *port_start = ++p;
        while (*p >= '0' && *p <= '9') {
            p++;
        }
        port_len = (size_t)(p - port_start);
        if (port_len == 0u || port_len >= sizeof(port_text)) {
            return -EINVAL;
        }
        memcpy(port_text, port_start, port_len);
        port_text[port_len] = '\0';
        if (fx_parse_u16(port_text, &out->port) != 0) {
            return -EINVAL;
        }
    }
    path_start = *p == '/' ? p : "/";
    if (snprintf(out->path, sizeof(out->path), "%s", path_start) >= (int)sizeof(out->path)) {
        return -ENAMETOOLONG;
    }
    return 0;
}

static bool fx_request_authorized(fx_server_t *server, const lt_http_request_t *request)
{
    const char *header;
    char token[FX_TOKEN_LEN] = "";

    header = lt_http_get_header(request, "X-Filexfer-Token");
    if (fx_token_ok(&server->manager, header)) {
        return true;
    }
    if (lt_http_query_get(request->query, "token", token, sizeof(token)) == 0 &&
        fx_token_ok(&server->manager, token)) {
        return true;
    }
    return false;
}

static int fx_send_error(fx_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static int fx_send_json(fx_client_t *client, int status, lt_buf_t *json)
{
    int rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8",
                                          (uint64_t)lt_buf_size(json), NULL);

    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static void fx_client_refresh(fx_client_t *client)
{
    uint32_t events = LT_FD_READABLE;

    if (client == NULL || client->watch == NULL) {
        return;
    }
    if (lt_buf_size(client->out) > 0u || client->file_fd >= 0) {
        events |= LT_FD_WRITABLE;
    }
    (void)lt_fd_update(client->watch, events);
}

static void fx_client_destroy(fx_client_t *client)
{
    fx_client_t **cursor;
    fx_server_t *server;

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

static int fx_read_file_all(const char *path, lt_buf_t *out)
{
    int fd;
    char chunk[8192];
    struct stat st;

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

static int fx_send_static(fx_client_t *client, const lt_http_request_t *request)
{
    char relative[1024];
    char path[1400];
    const char *url_path = request->path;
    lt_buf_t *body = NULL;
    int rc;

    if (strcmp(url_path, "/") == 0) {
        url_path = "/index.html";
    }
    if (url_path[0] == '/') {
        url_path++;
    }
    if (lt_path_normalize_relative(url_path, relative, sizeof(relative)) != 0 ||
        lt_path_join_under_root(FX_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return fx_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(4096u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = fx_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return fx_send_error(client, 404, "file not found");
    }
    rc = lt_http_append_response_head(client->out, 200, lt_path_mime_type(path),
                                      (uint64_t)lt_buf_size(body), NULL);
    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    lt_buf_free(body);
    return rc;
}

static int fx_send_health(fx_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc;

    rc = lt_buf_new(512u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "name", "filexfer", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "version", FX_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "uploads", (int64_t)client->server->manager.upload_count, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "tcp_port", (int64_t)client->server->tcp_port, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"capabilities\":[\"range-download\",\"resumable-upload\",\"tcp-put\",\"tcp-get\",\"sha256\"]}");
    if (rc == 0) {
        rc = fx_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int fx_handle_files(fx_client_t *client, const lt_http_request_t *request)
{
    char path[FX_MAX_PATH] = ".";
    lt_buf_t *json = NULL;
    int rc;

    (void)lt_http_query_get(request->query, "path", path, sizeof(path));
    rc = lt_buf_new(8192u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = fx_files_json(&client->server->manager, path, json);
    if (rc == 0) {
        rc = fx_send_json(client, 200, json);
    } else {
        rc = fx_send_error(client, 400, lt_strerror(rc));
    }
    lt_buf_free(json);
    return rc;
}

static int fx_send_download(fx_client_t *client, const lt_http_request_t *request, const char *relative, bool head_only)
{
    lt_file_info_t info;
    lt_http_range_t range;
    const char *range_header;
    char full[FX_MAX_PATH + 256];
    char extra[256];
    uint64_t start = 0u;
    uint64_t length;
    int status = 200;
    int rc;
    int fd;

    rc = lt_file_stat_under(client->server->manager.root, relative, &info);
    if (rc != 0 || !info.is_regular || info.is_symlink) {
        return fx_send_error(client, 404, "file not found");
    }
    range_header = lt_http_get_header(request, "Range");
    rc = lt_http_parse_range(range_header, info.size, &range);
    if (rc == -ERANGE) {
        (void)snprintf(extra, sizeof(extra), "Content-Range: bytes */%llu\r\n",
                       (unsigned long long)info.size);
        client->close_after_write = true;
        return lt_http_append_response_head(client->out, 416, "text/plain", 0u, extra);
    }
    if (rc != 0) {
        return fx_send_error(client, 400, "invalid range");
    }
    if (range.present) {
        status = 206;
        start = range.start;
        length = range.length;
        (void)snprintf(extra, sizeof(extra),
                       "Accept-Ranges: bytes\r\nContent-Range: bytes %llu-%llu/%llu\r\n",
                       (unsigned long long)range.start, (unsigned long long)range.end,
                       (unsigned long long)info.size);
    } else {
        length = info.size;
        (void)snprintf(extra, sizeof(extra), "Accept-Ranges: bytes\r\n");
    }
    rc = lt_file_join_root(client->server->manager.root, relative, full, sizeof(full));
    if (rc != 0) {
        return fx_send_error(client, 403, "invalid path");
    }
    fd = open(full, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        return fx_send_error(client, 404, "file not found");
    }
    if (lseek(fd, (off_t)start, SEEK_SET) < 0) {
        close(fd);
        return fx_send_error(client, 500, "seek failed");
    }
    rc = lt_http_append_response_head(client->out, status, lt_path_mime_type(relative), length, extra);
    client->close_after_write = true;
    if (head_only || rc != 0) {
        close(fd);
        return rc;
    }
    client->file_fd = fd;
    client->file_remaining = length;
    client->file_total = length;
    client->file_start = start;
    client->transfer = fx_transfer_add(&client->server->manager, FX_TRANSFER_DOWNLOAD, relative, info.size);
    fx_transfer_update(client->transfer, FX_TRANSFER_ACTIVE, start, NULL);
    return 0;
}

static int fx_handle_upload_create(fx_client_t *client, const char *body)
{
    char path[FX_MAX_PATH] = "";
    char sha[LT_SHA256_HEX_LEN] = "";
    int64_t size_i = 0;
    fx_upload_t *upload = NULL;
    lt_buf_t *json = NULL;
    int rc;
    int status = 201;

    (void)lt_json_get_string(body, "path", path, sizeof(path));
    (void)lt_json_get_string(body, "sha256", sha, sizeof(sha));
    if (lt_json_get_int64(body, "size", &size_i) != 0 || size_i < 0) {
        return fx_send_error(client, 400, "invalid size");
    }
    upload = fx_upload_find_active(&client->server->manager, path, (uint64_t)size_i, sha);
    if (upload != NULL) {
        status = 200;
    } else {
        rc = fx_upload_create(&client->server->manager, path, (uint64_t)size_i, sha, &upload);
        if (rc != 0) {
            return fx_send_error(client, 400, lt_strerror(rc));
        }
    }
    rc = lt_buf_new(1024u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = fx_upload_json(upload, json);
    if (rc == 0) {
        rc = fx_send_json(client, status, json);
    }
    lt_buf_free(json);
    return rc;
}

static int fx_handle_upload_head(fx_client_t *client, fx_upload_t *upload)
{
    char extra[128];

    (void)snprintf(extra, sizeof(extra), "Upload-Offset: %llu\r\nUpload-Length: %llu\r\n",
                   (unsigned long long)upload->offset, (unsigned long long)upload->size);
    client->close_after_write = true;
    return lt_http_append_no_body(client->out, 204, extra);
}

static int fx_handle_upload_patch(fx_client_t *client, const lt_http_request_t *request,
                                  const char *body, fx_upload_t *upload)
{
    uint64_t offset = 0u;
    char extra[128];
    int rc = lt_http_get_u64_header(request, "Upload-Offset", &offset);

    if (rc != 0) {
        return fx_send_error(client, 400, "missing upload offset");
    }
    rc = fx_upload_append(&client->server->manager, upload, offset, body, request->body_length);
    if (rc != 0) {
        return fx_send_error(client, rc == -ERANGE ? 409 : 400, lt_strerror(rc));
    }
    (void)snprintf(extra, sizeof(extra), "Upload-Offset: %llu\r\n",
                   (unsigned long long)upload->offset);
    client->close_after_write = true;
    return lt_http_append_no_body(client->out, 204, extra);
}

static int fx_handle_upload_commit(fx_client_t *client, fx_upload_t *upload)
{
    lt_buf_t *json = NULL;
    int rc = fx_upload_commit(&client->server->manager, upload);

    if (rc != 0) {
        return fx_send_error(client, 400, lt_strerror(rc));
    }
    rc = lt_buf_new(1024u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = fx_upload_json(upload, json);
    if (rc == 0) {
        rc = fx_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int fx_handle_transfers(fx_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(4096u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = fx_transfers_json(&client->server->manager, json);
    if (rc == 0) {
        rc = fx_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int fx_handle_request(fx_client_t *client, const lt_http_request_t *request, const char *body)
{
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return fx_send_health(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/") == 0) {
        return fx_send_static(client, request);
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/assets/", 8u) == 0) {
        return fx_send_static(client, request);
    }
    if (!fx_request_authorized(client->server, request)) {
        return fx_send_error(client, 403, "token rejected");
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/files") == 0) {
        return fx_handle_files(client, request);
    }
    if ((strcmp(request->method, "GET") == 0 || strcmp(request->method, "HEAD") == 0) &&
        strncmp(request->path, "/download/", 10u) == 0) {
        char rel[FX_MAX_PATH];
        if (lt_http_url_decode(request->path + 10u, rel, sizeof(rel)) != 0) {
            return fx_send_error(client, 400, "bad path");
        }
        return fx_send_download(client, request, rel, strcmp(request->method, "HEAD") == 0);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/uploads") == 0) {
        return fx_handle_upload_create(client, body);
    }
    if (strncmp(request->path, "/api/uploads/", 13u) == 0) {
        char id[FX_ID_LEN];
        char action[32] = "";
        const char *rest = request->path + 13u;
        const char *slash = strchr(rest, '/');
        fx_upload_t *upload;
        size_t id_len = slash == NULL ? strlen(rest) : (size_t)(slash - rest);

        if (id_len == 0u || id_len >= sizeof(id)) {
            return fx_send_error(client, 400, "bad upload id");
        }
        memcpy(id, rest, id_len);
        id[id_len] = '\0';
        if (slash != NULL) {
            (void)snprintf(action, sizeof(action), "%s", slash + 1u);
        }
        upload = fx_upload_find(&client->server->manager, id);
        if (upload == NULL) {
            return fx_send_error(client, 404, "upload not found");
        }
        if (strcmp(request->method, "HEAD") == 0 && action[0] == '\0') {
            return fx_handle_upload_head(client, upload);
        }
        if (strcmp(request->method, "PATCH") == 0 && action[0] == '\0') {
            return fx_handle_upload_patch(client, request, body, upload);
        }
        if (strcmp(request->method, "POST") == 0 && strcmp(action, "commit") == 0) {
            return fx_handle_upload_commit(client, upload);
        }
        if (strcmp(request->method, "DELETE") == 0 && action[0] == '\0') {
            int rc = fx_upload_cancel(&client->server->manager, upload);
            if (rc != 0) {
                return fx_send_error(client, 400, lt_strerror(rc));
            }
            client->close_after_write = true;
            return lt_http_append_no_body(client->out, 204, NULL);
        }
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/transfers") == 0) {
        return fx_handle_transfers(client);
    }
    return fx_send_error(client, 404, "not found");
}

static int fx_process_http(fx_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    const char *body;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in), &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return fx_send_error(client, 400, "bad request");
    }
    body = lt_buf_data(client->in) + request.body_offset;
    rc = fx_handle_request(client, &request, body);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static char *fx_line_end(char *data, size_t len)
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

static int fx_tcp_error(fx_client_t *client, const char *message)
{
    (void)lt_buf_appendf(client->out, "ERROR %s\n", message == NULL ? "failed" : message);
    client->close_after_write = true;
    return 0;
}

static int fx_tcp_handle_hello(fx_client_t *client, char **argv, int argc)
{
    if (argc < 2 || !fx_token_ok(&client->server->manager, argv[1])) {
        return fx_tcp_error(client, "token rejected");
    }
    return lt_buf_append_cstr(client->out, "OK filexfer/1\n");
}

static int fx_tcp_handle_put(fx_client_t *client, char **argv, int argc)
{
    char path[FX_MAX_PATH];
    uint64_t size;
    char *end = NULL;
    fx_upload_t *upload = NULL;
    int rc;

    if (argc < 4) {
        return fx_tcp_error(client, "bad put");
    }
    size = strtoull(argv[2], &end, 10);
    if (end == argv[2] || *end != '\0') {
        return fx_tcp_error(client, "bad size");
    }
    rc = fx_tcp_decode_path_arg(argv[1], path, sizeof(path));
    if (rc != 0) {
        return fx_tcp_error(client, "bad path");
    }
    rc = fx_upload_create(&client->server->manager, path, size, argv[3], &upload);
    if (rc != 0) {
        return fx_tcp_error(client, lt_strerror(rc));
    }
    client->tcp_upload = upload;
    client->tcp_state = FX_TCP_RECV_PUT;
    if (upload->transfer != NULL) {
        upload->transfer->kind = FX_TRANSFER_TCP_PUT;
    }
    client->transfer = upload->transfer;
    return lt_buf_appendf(client->out, "READY %s %llu %u\n", upload->id,
                          (unsigned long long)upload->offset, (unsigned)FX_CHUNK_SIZE);
}

static int fx_tcp_start_get(fx_client_t *client, char **argv, int argc)
{
    lt_file_info_t info;
    char path[FX_MAX_PATH];
    char full[FX_MAX_PATH + 256];
    char sha[LT_SHA256_HEX_LEN];
    uint64_t offset = 0u;
    char *end = NULL;
    int fd;
    int rc;

    if (argc < 2) {
        return fx_tcp_error(client, "bad get");
    }
    rc = fx_tcp_decode_path_arg(argv[1], path, sizeof(path));
    if (rc != 0) {
        return fx_tcp_error(client, "bad path");
    }
    if (argc >= 3) {
        offset = strtoull(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0') {
            return fx_tcp_error(client, "bad offset");
        }
    }
    rc = lt_file_stat_under(client->server->manager.root, path, &info);
    if (rc != 0 || !info.is_regular || info.is_symlink || offset > info.size) {
        return fx_tcp_error(client, "file not found");
    }
    rc = lt_file_join_root(client->server->manager.root, path, full, sizeof(full));
    if (rc != 0 || lt_sha256_file(full, sha) != 0) {
        return fx_tcp_error(client, "hash failed");
    }
    fd = open(full, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        return fx_tcp_error(client, "open failed");
    }
    if (lseek(fd, (off_t)offset, SEEK_SET) < 0) {
        close(fd);
        return fx_tcp_error(client, "seek failed");
    }
    client->file_fd = fd;
    client->file_remaining = info.size - offset;
    client->file_total = info.size - offset;
    client->file_start = offset;
    client->tcp_state = FX_TCP_SEND_FILE;
    client->transfer = fx_transfer_add(&client->server->manager, FX_TRANSFER_TCP_GET, path, info.size);
    fx_transfer_update(client->transfer, FX_TRANSFER_ACTIVE, offset, NULL);
    return lt_buf_appendf(client->out, "DATA %llu %s\n", (unsigned long long)info.size, sha);
}

static int fx_tcp_process_command(fx_client_t *client)
{
    while (lt_buf_size(client->in) > 0u) {
        char *data = lt_buf_mutable_data(client->in);
        size_t size = lt_buf_size(client->in);
        char *after = fx_line_end(data, size);
        char *argv[8];
        int argc = 0;
        char *save = NULL;
        char *token;
        size_t consumed;

        if (after == NULL) {
            return 0;
        }
        consumed = (size_t)(after - data);
        token = strtok_r(data, " \t", &save);
        while (token != NULL && argc < (int)(sizeof(argv) / sizeof(argv[0]))) {
            argv[argc++] = token;
            token = strtok_r(NULL, " \t", &save);
        }
        if (argc > 0) {
            if (strcmp(argv[0], "HELLO") == 0) {
                (void)fx_tcp_handle_hello(client, argv, argc);
            } else if (strcmp(argv[0], "PUT") == 0) {
                (void)fx_tcp_handle_put(client, argv, argc);
            } else if (strcmp(argv[0], "GET") == 0) {
                (void)fx_tcp_start_get(client, argv, argc);
            } else {
                (void)fx_tcp_error(client, "unknown command");
            }
        }
        (void)lt_buf_consume(client->in, consumed);
        if (client->tcp_state != FX_TCP_COMMAND || client->close_after_write) {
            break;
        }
    }
    return 0;
}

static int fx_tcp_process_put_payload(fx_client_t *client)
{
    while (client->tcp_upload != NULL && lt_buf_size(client->in) > 0u) {
        size_t want = lt_buf_size(client->in);
        uint64_t remaining = client->tcp_upload->size - client->tcp_upload->offset;
        int rc;

        if ((uint64_t)want > remaining) {
            want = (size_t)remaining;
        }
        rc = fx_upload_append(&client->server->manager, client->tcp_upload,
                              client->tcp_upload->offset, lt_buf_data(client->in), want);
        if (rc != 0) {
            fx_transfer_update(client->transfer, FX_TRANSFER_ERROR,
                               client->tcp_upload->offset, lt_strerror(rc));
            return fx_tcp_error(client, lt_strerror(rc));
        }
        (void)lt_buf_consume(client->in, want);
        if (client->transfer != NULL) {
            fx_transfer_update(client->transfer, FX_TRANSFER_ACTIVE, client->tcp_upload->offset, NULL);
        }
        if (client->tcp_upload->offset == client->tcp_upload->size) {
            rc = fx_upload_commit(&client->server->manager, client->tcp_upload);
            if (rc != 0) {
                fx_transfer_update(client->transfer, FX_TRANSFER_ERROR,
                                   client->tcp_upload->offset, lt_strerror(rc));
                return fx_tcp_error(client, lt_strerror(rc));
            }
            fx_transfer_update(client->transfer, FX_TRANSFER_DONE, client->tcp_upload->offset, NULL);
            (void)lt_buf_appendf(client->out, "DONE %s\n", client->tcp_upload->sha256);
            client->close_after_write = true;
            break;
        }
    }
    return 0;
}

static int fx_process_tcp(fx_client_t *client)
{
    int rc;

    if (client->tcp_state == FX_TCP_COMMAND) {
        rc = fx_tcp_process_command(client);
        if (rc != 0) {
            return rc;
        }
    }
    if (client->tcp_state == FX_TCP_RECV_PUT) {
        return fx_tcp_process_put_payload(client);
    }
    return 0;
}

static int fx_client_flush_file(fx_client_t *client)
{
    while (lt_buf_size(client->out) == 0u && client->file_fd >= 0 && client->file_remaining > 0u) {
        char chunk[32768];
        size_t want = client->file_remaining > sizeof(chunk) ? sizeof(chunk) : (size_t)client->file_remaining;
        ssize_t n = read(client->file_fd, chunk, want);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (n == 0) {
            break;
        }
        client->file_remaining -= (uint64_t)n;
        if (client->transfer != NULL) {
            uint64_t sent = client->file_total - client->file_remaining;
            fx_transfer_update(client->transfer,
                               client->file_remaining == 0u ? FX_TRANSFER_DONE : FX_TRANSFER_ACTIVE,
                               client->file_start + sent, NULL);
        }
        if (lt_buf_append(client->out, chunk, (size_t)n) != 0) {
            return -ENOMEM;
        }
    }
    if (client->file_fd >= 0 && client->file_remaining == 0u && lt_buf_size(client->out) == 0u) {
        close(client->file_fd);
        client->file_fd = -1;
        client->close_after_write = true;
    }
    return 0;
}

static void fx_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    fx_client_t *client = (fx_client_t *)user_data;
    char buf[32768];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        fx_client_destroy(client);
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
                fx_client_destroy(client);
                return;
            }
            if (n == 0) {
                fx_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > FX_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                fx_client_destroy(client);
                return;
            }
        }
        if ((client->kind == FX_CLIENT_HTTP ? fx_process_http(client) : fx_process_tcp(client)) != 0) {
            fx_client_destroy(client);
            return;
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
                fx_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && fx_client_flush_file(client) != 0) {
            fx_client_destroy(client);
            return;
        }
        if (lt_buf_size(client->out) == 0u && client->file_fd < 0 && client->close_after_write) {
            fx_client_destroy(client);
            return;
        }
    }
    if (lt_buf_size(client->out) > FX_OUT_LIMIT) {
        fx_client_destroy(client);
        return;
    }
    fx_client_refresh(client);
}

static void fx_accept_one(fx_server_t *server, int fd, fx_client_kind_t kind)
{
    for (;;) {
        fx_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= FX_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (fx_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->kind = kind;
        client->fd = client_fd;
        client->file_fd = -1;
        if (lt_buf_new(4096u, &client->in) != 0 ||
            lt_buf_new(4096u, &client->out) != 0 ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, fx_client_cb, client, &client->watch) != 0) {
            fx_client_destroy(client);
            continue;
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
    }
}

static void fx_http_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    (void)loop;
    (void)watch;
    (void)events;
    fx_accept_one((fx_server_t *)user_data, fd, FX_CLIENT_HTTP);
}

static void fx_tcp_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    (void)loop;
    (void)watch;
    (void)events;
    fx_accept_one((fx_server_t *)user_data, fd, FX_CLIENT_TCP);
}

static int fx_server_start(fx_server_t *server)
{
    int rc;

    rc = lt_loop_new(&server->loop);
    if (rc != 0) {
        return rc;
    }
    rc = lt_tcp_listen(server->host, server->port, 128, &server->http_fd);
    if (rc != 0) {
        lt_log_error("HTTP listen failed on %s:%u: %s", server->host, (unsigned)server->port, lt_strerror(rc));
        return rc;
    }
    rc = lt_tcp_listen(server->host, server->tcp_port, 128, &server->tcp_fd);
    if (rc != 0) {
        lt_log_error("TCP listen failed on %s:%u: %s", server->host, (unsigned)server->tcp_port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->http_fd, LT_FD_READABLE, fx_http_accept_cb, server, &server->http_watch);
    rc = rc != 0 ? rc : lt_fd_watch(server->loop, server->tcp_fd, LT_FD_READABLE, fx_tcp_accept_cb, server, &server->tcp_watch);
    if (rc != 0) {
        return rc;
    }
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    lt_log_info("filexfer HTTP listening on http://%s:%u", server->host, (unsigned)server->port);
    lt_log_info("filexfer TCP listening on %s:%u", server->host, (unsigned)server->tcp_port);
    printf("filexfer token: %s\n", server->manager.token);
    fflush(stdout);
    return lt_loop_run(server->loop);
}

static void fx_server_cleanup(fx_server_t *server)
{
    while (server->clients != NULL) {
        fx_client_destroy(server->clients);
    }
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->http_watch);
    lt_fd_free(server->tcp_watch);
    if (server->http_fd >= 0) {
        close(server->http_fd);
    }
    if (server->tcp_fd >= 0) {
        close(server->tcp_fd);
    }
    lt_loop_free(server->loop);
}

static int fx_cmd_serve(int argc, char **argv)
{
    fx_server_t server;
    const char *root = ".";
    const char *token = "auto";
    int i;
    int rc;
    bool tcp_port_set = false;

    memset(&server, 0, sizeof(server));
    server.http_fd = -1;
    server.tcp_fd = -1;
    (void)snprintf(server.host, sizeof(server.host), "%s", "127.0.0.1");
    server.port = 8090u;
    server.tcp_port = 8091u;
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = fx_arg_value(argc, argv, &i, "--root")) != NULL) {
            root = value;
        } else if ((value = fx_arg_value(argc, argv, &i, "--bind")) != NULL) {
            (void)snprintf(server.host, sizeof(server.host), "%s", value);
        } else if ((value = fx_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (fx_parse_u16(value, &server.port) != 0) {
                return 1;
            }
            if (!tcp_port_set && fx_default_tcp_port(server.port, &server.tcp_port) != 0) {
                fprintf(stderr, "--port 65535 requires explicit --tcp-port\n");
                return 1;
            }
        } else if ((value = fx_arg_value(argc, argv, &i, "--tcp-port")) != NULL) {
            if (fx_parse_u16(value, &server.tcp_port) != 0) {
                return 1;
            }
            tcp_port_set = true;
        } else if ((value = fx_arg_value(argc, argv, &i, "--token")) != NULL) {
            token = value;
        } else {
            fx_usage(stderr, argv[0]);
            return 1;
        }
    }
    fx_manager_init(&server.manager, root, token);
    rc = fx_manager_prepare(&server.manager);
    if (rc != 0) {
        fprintf(stderr, "prepare root failed: %s\n", lt_strerror(rc));
        return 1;
    }
    rc = fx_server_start(&server);
    fx_server_cleanup(&server);
    return rc == 0 ? 0 : 1;
}

static int fx_http_request_raw(const fx_url_t *url, const char *method, const char *token,
                               const char *content_type, const char *extra_headers,
                               const void *body, size_t body_len, lt_buf_t **out_body,
                               char *out_headers, size_t out_headers_size)
{
    int fd = -1;
    lt_buf_t *request = NULL;
    lt_buf_t *response = NULL;
    char buf[8192];
    int rc;

    if (url == NULL || method == NULL || (body == NULL && body_len > 0u)) {
        return -EINVAL;
    }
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
                        "%s %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nX-Filexfer-Token: %s\r\nContent-Length: %zu\r\n",
                        method, url->path, url->host, token == NULL ? "" : token, body_len);
    if (content_type != NULL && content_type[0] != '\0') {
        rc = rc != 0 ? rc : lt_buf_appendf(request, "Content-Type: %s\r\n", content_type);
    }
    if (extra_headers != NULL && extra_headers[0] != '\0') {
        rc = rc != 0 ? rc : lt_buf_append_cstr(request, extra_headers);
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(request, "\r\n");
    rc = rc != 0 ? rc : lt_buf_append(request, body, body_len);
    if (rc != 0) {
        close(fd);
        lt_buf_free(request);
        lt_buf_free(response);
        return rc;
    }
    if (fx_write_all(fd, lt_buf_data(request), lt_buf_size(request)) != 0) {
        close(fd);
        lt_buf_free(request);
        lt_buf_free(response);
        return -EIO;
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
    if (rc != 0) {
        lt_buf_free(response);
        return rc;
    }
    {
        int status = 0;
        const char *head_end = strstr(lt_buf_data(response), "\r\n\r\n");

        if (sscanf(lt_buf_data(response), "HTTP/%*s %d", &status) != 1) {
            lt_buf_free(response);
            return -EIO;
        }
        if (out_headers != NULL && out_headers_size > 0u) {
            size_t head_len = head_end == NULL ? lt_buf_size(response) : (size_t)(head_end - lt_buf_data(response));
            if (head_len >= out_headers_size) {
                lt_buf_free(response);
                return -ENOSPC;
            }
            memcpy(out_headers, lt_buf_data(response), head_len);
            out_headers[head_len] = '\0';
        }
        rc = fx_http_status_to_error(status);
        if (rc != 0) {
            lt_buf_free(response);
            return rc;
        }
    }
    if (out_body != NULL) {
        const char *head_end = strstr(lt_buf_data(response), "\r\n\r\n");
        lt_buf_t *body_buf = NULL;
        if (head_end != NULL && lt_buf_new(1024u, &body_buf) == 0) {
            size_t off = (size_t)(head_end + 4u - lt_buf_data(response));
            (void)lt_buf_append(body_buf, lt_buf_data(response) + off, lt_buf_size(response) - off);
            *out_body = body_buf;
        } else {
            *out_body = response;
            response = NULL;
        }
    }
    lt_buf_free(response);
    return 0;
}

static int fx_http_simple(const fx_url_t *url, const char *method, const char *token,
                          const char *body, lt_buf_t **out_body)
{
    size_t body_len = body == NULL ? 0u : strlen(body);

    return fx_http_request_raw(url, method, token, "application/json", NULL,
                               body, body_len, out_body, NULL, 0u);
}

static int fx_cmd_list(int argc, char **argv)
{
    fx_url_t url;
    const char *token = NULL;
    const char *path = ".";
    char encoded[FX_MAX_PATH * 3u];
    lt_buf_t *body = NULL;
    int i;

    if (argc < 3 || fx_parse_url(argv[2], &url) != 0) {
        fx_usage(stderr, argv[0]);
        return 1;
    }
    for (i = 3; i < argc; i++) {
        const char *value;
        if ((value = fx_arg_value(argc, argv, &i, "--token")) != NULL) {
            token = value;
        } else if ((value = fx_arg_value(argc, argv, &i, "--path")) != NULL) {
            path = value;
        } else {
            fx_usage(stderr, argv[0]);
            return 1;
        }
    }
    if (fx_url_encode_component(path, encoded, sizeof(encoded)) != 0 ||
        snprintf(url.path, sizeof(url.path), "/api/files?path=%s", encoded) >= (int)sizeof(url.path)) {
        fprintf(stderr, "path is too long\n");
        return 1;
    }
    if (fx_http_simple(&url, "GET", token, NULL, &body) != 0 || body == NULL) {
        fprintf(stderr, "list failed\n");
        lt_buf_free(body);
        return 1;
    }
    fputs(lt_buf_data(body), stdout);
    lt_buf_free(body);
    return 0;
}

static int fx_cmd_push_http_resume(const fx_url_t *base_url, const char *local,
                                   const char *remote, const char *token,
                                   const char sha[LT_SHA256_HEX_LEN], uint64_t size)
{
    fx_url_t url = *base_url;
    lt_buf_t *body = NULL;
    lt_buf_t *json = NULL;
    char upload_id[FX_ID_LEN];
    int64_t offset_i = 0;
    int64_t chunk_i = 0;
    uint64_t offset;
    uint64_t chunk_size;
    int fd = -1;
    char chunk[32768];
    int rc;

    rc = lt_buf_new(512u, &json);
    if (rc != 0) {
        return 1;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "path", remote, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "size", (int64_t)size, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "sha256", sha, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc != 0) {
        lt_buf_free(json);
        return 1;
    }
    (void)snprintf(url.path, sizeof(url.path), "/api/uploads");
    rc = fx_http_simple(&url, "POST", token, lt_buf_data(json), &body);
    lt_buf_free(json);
    if (rc != 0 || body == NULL ||
        lt_json_get_string(lt_buf_data(body), "upload_id", upload_id, sizeof(upload_id)) != 0 ||
        lt_json_get_int64(lt_buf_data(body), "offset", &offset_i) != 0 ||
        lt_json_get_int64(lt_buf_data(body), "chunk_size", &chunk_i) != 0 ||
        offset_i < 0 || chunk_i <= 0 || (uint64_t)offset_i > size) {
        lt_buf_free(body);
        fprintf(stderr, "resume upload create failed\n");
        return 1;
    }
    lt_buf_free(body);
    offset = (uint64_t)offset_i;
    chunk_size = (uint64_t)chunk_i;
    if (chunk_size > sizeof(chunk)) {
        chunk_size = sizeof(chunk);
    }

    fd = open(local, O_RDONLY | O_CLOEXEC);
    if (fd < 0 || lseek(fd, (off_t)offset, SEEK_SET) < 0) {
        if (fd >= 0) {
            close(fd);
        }
        return 1;
    }
    while (offset < size) {
        char extra[128];
        char headers[1024];
        size_t want = size - offset > chunk_size ? (size_t)chunk_size : (size_t)(size - offset);
        ssize_t n = read(fd, chunk, want);
        uint64_t next_offset = offset + (uint64_t)(n > 0 ? n : 0);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            return 1;
        }
        if (n == 0) {
            break;
        }
        (void)snprintf(url.path, sizeof(url.path), "/api/uploads/%s", upload_id);
        (void)snprintf(extra, sizeof(extra), "Upload-Offset: %llu\r\n",
                       (unsigned long long)offset);
        headers[0] = '\0';
        rc = fx_http_request_raw(&url, "PATCH", token, "application/octet-stream",
                                 extra, chunk, (size_t)n, NULL, headers, sizeof(headers));
        if (rc != 0) {
            close(fd);
            fprintf(stderr, "resume upload patch failed at %llu\n", (unsigned long long)offset);
            return 1;
        }
        if (fx_response_header_u64(headers, "Upload-Offset", &next_offset) != 0) {
            next_offset = offset + (uint64_t)n;
        }
        if (next_offset <= offset || next_offset > size) {
            close(fd);
            return 1;
        }
        offset = next_offset;
    }
    close(fd);
    if (offset != size) {
        return 1;
    }
    (void)snprintf(url.path, sizeof(url.path), "/api/uploads/%s/commit", upload_id);
    rc = fx_http_simple(&url, "POST", token, NULL, &body);
    lt_buf_free(body);
    if (rc != 0) {
        fprintf(stderr, "resume upload commit failed\n");
        return 1;
    }
    printf("DONE %s\n", sha);
    return 0;
}

static int fx_tcp_read_line(int fd, char *out, size_t out_size)
{
    size_t len = 0u;

    while (len + 1u < out_size) {
        char c;
        ssize_t n = read(fd, &c, 1u);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (n == 0) {
            return -EPIPE;
        }
        if (c == '\n') {
            if (len > 0u && out[len - 1u] == '\r') {
                len--;
            }
            out[len] = '\0';
            return 0;
        }
        out[len++] = c;
    }
    return -ENOSPC;
}

static int fx_tcp_hello(int fd, const char *token)
{
    char line[256];
    int n = snprintf(line, sizeof(line), "HELLO %s filexfer/1\n", token == NULL ? "" : token);

    if (n < 0 || (size_t)n >= sizeof(line) || fx_write_all(fd, line, (size_t)n) != 0) {
        return -EIO;
    }
    if (fx_tcp_read_line(fd, line, sizeof(line)) != 0) {
        return -EIO;
    }
    return strncmp(line, "OK ", 3u) == 0 ? 0 : -EACCES;
}

static int fx_cmd_push(int argc, char **argv)
{
    const char *local;
    const char *token = NULL;
    fx_url_t url;
    char remote[FX_MAX_PATH];
    char remote_arg[FX_MAX_PATH * 3u];
    char sha[LT_SHA256_HEX_LEN];
    struct stat st;
    int fd = -1;
    int in = -1;
    char line[FX_MAX_PATH * 3u + 128u];
    char chunk[32768];
    int i;
    uint16_t tcp_port;
    bool resume = strcmp(argv[1], "resume") == 0;

    if (argc < 4 || fx_parse_url(argv[3], &url) != 0) {
        fx_usage(stderr, argv[0]);
        return 1;
    }
    if (fx_default_tcp_port(url.port, &tcp_port) != 0) {
        fprintf(stderr, "HTTP port 65535 requires --tcp-port\n");
        return 1;
    }
    local = argv[2];
    for (i = 4; i < argc; i++) {
        const char *value;
        if ((value = fx_arg_value(argc, argv, &i, "--token")) != NULL) {
            token = value;
        } else if ((value = fx_arg_value(argc, argv, &i, "--tcp-port")) != NULL) {
            if (fx_parse_u16(value, &tcp_port) != 0) {
                return 1;
            }
        } else if (strcmp(argv[i], "--resume") == 0) {
            resume = true;
        } else {
            fx_usage(stderr, argv[0]);
            return 1;
        }
    }
    if (stat(local, &st) != 0 || !S_ISREG(st.st_mode) || lt_sha256_file(local, sha) != 0) {
        fprintf(stderr, "cannot read %s\n", local);
        return 1;
    }
    if (url.path[strlen(url.path) - 1u] == '/') {
        (void)snprintf(remote, sizeof(remote), "%s%s", url.path + 1u, fx_basename(local));
    } else {
        (void)snprintf(remote, sizeof(remote), "%s", url.path[0] == '/' ? url.path + 1u : url.path);
    }
    if (resume) {
        return fx_cmd_push_http_resume(&url, local, remote, token, sha, (uint64_t)st.st_size);
    }
    if (fx_url_encode_component(remote, remote_arg, sizeof(remote_arg)) != 0) {
        fprintf(stderr, "remote path is too long\n");
        return 1;
    }
    if (lt_tcp_connect(url.host, tcp_port, false, &fd) != 0 ||
        fx_tcp_hello(fd, token) != 0) {
        fprintf(stderr, "connect failed\n");
        if (fd >= 0) {
            close(fd);
        }
        return 1;
    }
    {
        int n;
        line[0] = '\0';
        n = snprintf(line, sizeof(line), "PUT %s %llu %s\n", remote_arg, (unsigned long long)st.st_size, sha);
        if (n < 0 || (size_t)n >= sizeof(line) || fx_write_all(fd, line, (size_t)n) != 0 ||
            fx_tcp_read_line(fd, line, sizeof(line)) != 0 || strncmp(line, "READY ", 6u) != 0) {
            fprintf(stderr, "PUT rejected: %s\n", line);
            close(fd);
            return 1;
        }
    }
    in = open(local, O_RDONLY | O_CLOEXEC);
    if (in < 0) {
        close(fd);
        return 1;
    }
    for (;;) {
        ssize_t n = read(in, chunk, sizeof(chunk));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        if (fx_write_all(fd, chunk, (size_t)n) != 0) {
            break;
        }
    }
    close(in);
    if (fx_tcp_read_line(fd, line, sizeof(line)) != 0 || strncmp(line, "DONE ", 5u) != 0) {
        fprintf(stderr, "upload failed: %s\n", line);
        close(fd);
        return 1;
    }
    puts(line);
    close(fd);
    return 0;
}

static int fx_cmd_pull(int argc, char **argv)
{
    const char *token = NULL;
    const char *output = NULL;
    fx_url_t url;
    int fd = -1;
    int out = -1;
    char path[FX_MAX_PATH];
    char path_arg[FX_MAX_PATH * 3u];
    char line[FX_MAX_PATH * 3u + 128u];
    uint64_t size;
    uint64_t offset = 0u;
    uint64_t got = 0u;
    char *end = NULL;
    int i;
    uint16_t tcp_port;
    bool resume = false;

    if (argc < 3 || fx_parse_url(argv[2], &url) != 0) {
        fx_usage(stderr, argv[0]);
        return 1;
    }
    if (fx_default_tcp_port(url.port, &tcp_port) != 0) {
        fprintf(stderr, "HTTP port 65535 requires --tcp-port\n");
        return 1;
    }
    for (i = 3; i < argc; i++) {
        const char *value;
        if ((value = fx_arg_value(argc, argv, &i, "--token")) != NULL) {
            token = value;
        } else if ((value = fx_arg_value(argc, argv, &i, "--output")) != NULL) {
            output = value;
        } else if ((value = fx_arg_value(argc, argv, &i, "--tcp-port")) != NULL) {
            if (fx_parse_u16(value, &tcp_port) != 0) {
                return 1;
            }
        } else if (strcmp(argv[i], "--resume") == 0) {
            resume = true;
        } else {
            fx_usage(stderr, argv[0]);
            return 1;
        }
    }
    if (output == NULL) {
        output = fx_basename(url.path);
    }
    if (strncmp(url.path, "/files/", 7u) == 0) {
        (void)snprintf(path, sizeof(path), "%s", url.path + 7u);
    } else if (strncmp(url.path, "/download/", 10u) == 0) {
        (void)snprintf(path, sizeof(path), "%s", url.path + 10u);
    } else {
        (void)snprintf(path, sizeof(path), "%s", url.path[0] == '/' ? url.path + 1u : url.path);
    }
    if (lt_http_url_decode(path, path, sizeof(path)) != 0 ||
        fx_url_encode_component(path, path_arg, sizeof(path_arg)) != 0) {
        fprintf(stderr, "path is too long\n");
        return 1;
    }
    if (resume) {
        struct stat st;
        if (stat(output, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            offset = (uint64_t)st.st_size;
            got = offset;
        }
    }
    if (lt_tcp_connect(url.host, tcp_port, false, &fd) != 0 ||
        fx_tcp_hello(fd, token) != 0) {
        fprintf(stderr, "connect failed\n");
        if (fd >= 0) {
            close(fd);
        }
        return 1;
    }
    {
        int n;
        line[0] = '\0';
        n = snprintf(line, sizeof(line), "GET %s %llu\n", path_arg, (unsigned long long)offset);
        if (n < 0 || (size_t)n >= sizeof(line) || fx_write_all(fd, line, (size_t)n) != 0 ||
            fx_tcp_read_line(fd, line, sizeof(line)) != 0 || strncmp(line, "DATA ", 5u) != 0) {
            fprintf(stderr, "GET rejected: %s\n", line);
            close(fd);
            return 1;
        }
    }
    size = strtoull(line + 5u, &end, 10);
    if (end == line + 5u) {
        close(fd);
        return 1;
    }
    if (offset > size) {
        close(fd);
        return 1;
    }
    out = open(output, O_WRONLY | O_CREAT | (resume ? O_APPEND : O_TRUNC) | O_CLOEXEC, 0644);
    if (out < 0) {
        close(fd);
        return 1;
    }
    while (got < size) {
        char chunk[32768];
        size_t want = size - got > sizeof(chunk) ? sizeof(chunk) : (size_t)(size - got);
        ssize_t n = read(fd, chunk, want);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        if (fx_write_all(out, chunk, (size_t)n) != 0) {
            break;
        }
        got += (uint64_t)n;
    }
    close(out);
    close(fd);
    return got == size ? 0 : 1;
}

static int fx_cmd_cancel(int argc, char **argv)
{
    const char *server = NULL;
    const char *token = NULL;
    fx_url_t url;
    lt_buf_t *body = NULL;
    int i;

    if (argc < 3) {
        fx_usage(stderr, argv[0]);
        return 1;
    }
    for (i = 3; i < argc; i++) {
        const char *value;
        if ((value = fx_arg_value(argc, argv, &i, "--server")) != NULL) {
            server = value;
        } else if ((value = fx_arg_value(argc, argv, &i, "--token")) != NULL) {
            token = value;
        } else {
            fx_usage(stderr, argv[0]);
            return 1;
        }
    }
    if (server == NULL || fx_parse_url(server, &url) != 0) {
        return 1;
    }
    (void)snprintf(url.path, sizeof(url.path), "/api/uploads/%s", argv[2]);
    if (fx_http_simple(&url, "DELETE", token, NULL, &body) != 0) {
        lt_buf_free(body);
        return 1;
    }
    lt_buf_free(body);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        fx_usage(argc < 2 ? stderr : stdout, argc > 0 ? argv[0] : "filexfer");
        return argc < 2 ? 1 : 0;
    }
    if (strcmp(argv[1], "serve") == 0) {
        return fx_cmd_serve(argc, argv);
    }
    if (strcmp(argv[1], "list") == 0) {
        return fx_cmd_list(argc, argv);
    }
    if (strcmp(argv[1], "push") == 0 || strcmp(argv[1], "resume") == 0) {
        return fx_cmd_push(argc, argv);
    }
    if (strcmp(argv[1], "pull") == 0) {
        return fx_cmd_pull(argc, argv);
    }
    if (strcmp(argv[1], "cancel") == 0) {
        return fx_cmd_cancel(argc, argv);
    }
    fx_usage(stderr, argv[0]);
    return 1;
}
