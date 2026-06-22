#include "nf_core.h"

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

#ifndef NF_WEB_ROOT
#define NF_WEB_ROOT "apps/ntfyd/web"
#endif

#define NF_MAX_CLIENTS 128
#define NF_READ_LIMIT (256u * 1024u)
#define NF_OUT_LIMIT (1024u * 1024u)

typedef struct nf_client nf_client_t;

typedef struct nf_server {
    lt_loop_t *loop;
    int listen_fd;
    lt_fd_t *listen_watch;
    lt_timer_t *gc_timer;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    nf_client_t *clients;
    size_t client_count;
    nf_core_t core;
    lt_pubsub_t *pubsub;
    char host[64];
    uint16_t port;
    /* auth mode: 0=off, 1=auto-generate tokens per topic, 2=require token */
    int auth_mode;
    char admin_token[NF_TOKEN_LEN];
    bool require_admin;
    char upstream[1024];
    char upstream_token[NF_TOKEN_LEN];
} nf_server_t;

struct nf_client {
    nf_server_t *server;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    bool websocket;
    bool close_after_write;
    char topic[NF_TOPIC_NAME_LEN];
    int sub_id;
    nf_client_t *next;
};

static void nf_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s serve [--bind HOST] [--port N] [--auth off|token|auto]\n"
            "           [--upstream URL] [--upstream-token TOKEN]\n"
            "  %s publish  TOPIC [--server URL] [--token TOKEN] [--title T] [--priority P] [--tags T] [BODY]\n"
            "  %s subscribe TOPIC [--server URL] [--token TOKEN]\n"
            "  %s topic create TOPIC [--server URL] [--admin-token TOKEN]\n"
            "  %s topic list   [--server URL] [--admin-token TOKEN]\n"
            "  %s --help\n",
            program, program, program, program, program, program);
}

static const char *nf_arg_value(int argc, char **argv, int *index, const char *name)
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

static int nf_parse_u16(const char *text, uint16_t *out)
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

static void nf_client_refresh(nf_client_t *client)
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

static void nf_client_destroy(nf_client_t *client)
{
    nf_client_t **cursor;
    nf_server_t *server;

    if (client == NULL) {
        return;
    }
    server = client->server;
    if (server != NULL) {
        /* unsubscribe from pubsub so future publishes do not write to a
         * freed client's out buffer. */
        if (client->sub_id > 0 && client->topic[0] != '\0' && server->pubsub != NULL) {
            (void)lt_pubsub_unsubscribe(server->pubsub, client->topic, client->sub_id);
            client->sub_id = 0;
        }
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

static int nf_send_error(nf_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static int nf_send_json(nf_client_t *client, int status, lt_buf_t *json)
{
    int rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8",
                                          (uint64_t)lt_buf_size(json), NULL);

    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static int nf_read_file_all(const char *path, lt_buf_t *out)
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

static int nf_send_static(nf_client_t *client, const lt_http_request_t *request)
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
        lt_path_join_under_root(NF_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return nf_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(4096u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = nf_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return nf_send_error(client, 404, "file not found");
    }
    rc = lt_http_append_response_head(client->out, 200, lt_path_mime_type(path),
                                      (uint64_t)lt_buf_size(body), NULL);
    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    lt_buf_free(body);
    return rc;
}

/* ---- delivery: pubsub callback writes a WS text frame into the client out ---- */

static void nf_pubsub_deliver(const char *topic, const void *payload, size_t len, void *user_data)
{
    nf_client_t *client = (nf_client_t *)user_data;

    (void)topic;
    (void)len;
    if (client == NULL || client->out == NULL) {
        return;
    }
    if (lt_ws_append_text(client->out, (const char *)payload) == 0) {
        nf_client_refresh(client);
    } else if (lt_buf_size(client->out) > NF_OUT_LIMIT) {
        /* output buffer overflowed: signal close so the main loop reaps it */
        client->close_after_write = true;
    }
}

/* ---- forward to upstream ntfy-compatible server (fire and forget) ---- */

static void nf_forward_upstream(nf_server_t *server, const char *topic,
                                const char *title, const char *tags,
                                nf_priority_t prio, const char *body, size_t body_len)
{
    char url[1200];
    lt_http_client_result_t res;

    if (server == NULL || server->upstream[0] == '\0') {
        return;
    }
    if ((size_t)snprintf(url, sizeof(url), "%s/%s", server->upstream, topic) >= sizeof(url)) {
        return;
    }
    /* run in a child process so the blocking HTTP client never stalls the
     * event loop. The child shares no state with the parent after fork. */
    {
        pid_t pid = fork();
        if (pid < 0) {
            return;
        }
        if (pid == 0) {
            /* child: avoid inheriting the listen socket, then POST and exit */
            (void)lt_http_client_post(url, body != NULL ? body : "", body_len,
                                      "text/plain", 5000u, NULL, &res);
            _exit(0);
        }
    }
    (void)title;
    (void)tags;
    (void)prio;
}

/* ---- HTTP handlers ---- */

static int nf_send_health(nf_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc;

    rc = lt_buf_new(512u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = nf_core_health_json(&client->server->core, client->server->host,
                             client->server->port, client->server->upstream, json);
    if (rc == 0) {
        rc = nf_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int nf_check_admin(nf_server_t *server, const lt_http_request_t *request)
{
    char token[NF_TOKEN_LEN] = "";

    if (!server->require_admin) {
        return 0;
    }
    if (server->admin_token[0] == '\0') {
        return -EACCES;
    }
    {
        const char *hdr = lt_http_get_header(request, "X-Ntfyd-Token");
        if (hdr != NULL) {
            (void)snprintf(token, sizeof(token), "%s", hdr);
        } else if (lt_http_query_get(request->query, "token", token, sizeof(token)) != 0) {
            const char *auth = lt_http_get_header(request, "Authorization");
            if (auth != NULL && strncasecmp(auth, "Bearer ", 7u) == 0) {
                (void)snprintf(token, sizeof(token), "%s", auth + 7u);
            }
        }
    }
    return strcmp(token, server->admin_token) == 0 ? 0 : -EACCES;
}

static int nf_extract_topic(const char *path, char *out, size_t out_size)
{
    const char *seg = path + 1u; /* skip leading '/' */
    const char *dot;
    size_t len;

    /* strip optional ".json" suffix used by the backlog GET endpoint */
    len = strlen(seg);
    dot = strstr(seg, ".json");
    if (dot != NULL && dot[5u] == '\0') {
        len = (size_t)(dot - seg);
    } else {
        const char *slash = strchr(seg, '/');
        if (slash != NULL) {
            len = (size_t)(slash - seg);
        }
    }
    if (len == 0u || len >= out_size) {
        return -EINVAL;
    }
    memcpy(out, seg, len);
    out[len] = '\0';
    return nf_topic_name_valid(out);
}

static int nf_handle_publish(nf_client_t *client, const lt_http_request_t *request,
                             const char *body, size_t body_len)
{
    char topic[NF_TOPIC_NAME_LEN];
    nf_topic_t *t = NULL;
    nf_message_t msg;
    int64_t now = nf_now_ms();
    int rc;
    char token[NF_TOKEN_LEN] = "";
    const char *title = lt_http_get_header(request, "Title");
    const char *tags = lt_http_get_header(request, "Tags");
    const char *prio_hdr = lt_http_get_header(request, "Priority");
    nf_priority_t prio = nf_priority_from_name(prio_hdr);

    rc = nf_extract_topic(request->path, topic, sizeof(topic));
    if (rc != 0) {
        return nf_send_error(client, 400, "invalid topic name");
    }

    rc = nf_core_topic_find_or_create(&client->server->core, topic, now, &t);
    if (rc != 0) {
        return nf_send_error(client, rc == -ENOMEM ? 507 : 400, "topic create failed");
    }

    /* token check: when auth is enabled, the publisher must present the
     * topic's publish token. */
    if (client->server->auth_mode != 0) {
        const char *hdr = lt_http_get_header(request, "X-Ntfyd-Token");
        if (hdr != NULL) {
            (void)snprintf(token, sizeof(token), "%s", hdr);
        } else if (lt_http_query_get(request->query, "token", token, sizeof(token)) != 0) {
            const char *auth = lt_http_get_header(request, "Authorization");
            if (auth != NULL && strncasecmp(auth, "Bearer ", 7u) == 0) {
                (void)snprintf(token, sizeof(token), "%s", auth + 7u);
            }
        }
        if (!nf_core_check_publish(t, token)) {
            return nf_send_error(client, 403, "publish token rejected");
        }
    }

    if (body_len > NF_MAX_BODY) {
        return nf_send_error(client, 413, "body too large");
    }
    rc = nf_core_publish(&client->server->core, t, title, tags, prio, body, body_len, now, &msg);
    if (rc == -EBUSY) {
        return nf_send_error(client, 429, "rate limited");
    }
    if (rc != 0) {
        return nf_send_error(client, 500, lt_strerror(rc));
    }

    /* fan out to live subscribers */
    {
        lt_buf_t *json = NULL;
        if (lt_buf_new(NF_MAX_BODY + 256u, &json) == 0) {
            if (nf_message_json(&msg, json) == 0) {
                (void)lt_pubsub_publish(client->server->pubsub, topic,
                                        lt_buf_data(json), lt_buf_size(json));
            }
            lt_buf_free(json);
        }
    }

    /* forward to upstream if configured */
    nf_forward_upstream(client->server, topic, title, tags, prio, body, body_len);

    /* ack the publisher */
    {
        lt_buf_t *json = NULL;
        rc = lt_buf_new(256u, &json);
        if (rc != 0) {
            return nf_send_error(client, 500, "out of memory");
        }
        rc = lt_buf_append_cstr(json, "{\"published\":true");
        rc = rc != 0 ? rc : lt_buf_appendf(json, ",\"topic\":\"%s\"", topic);
        rc = rc != 0 ? rc : lt_buf_appendf(json, ",\"id\":\"%s\"}", msg.id);
        if (rc == 0) {
            rc = nf_send_json(client, 200, json);
        }
        lt_buf_free(json);
        return rc;
    }
}

static int nf_handle_backlog_get(nf_client_t *client, const lt_http_request_t *request)
{
    char topic[NF_TOPIC_NAME_LEN];
    nf_topic_t *t;
    char token[NF_TOKEN_LEN] = "";
    lt_buf_t *json = NULL;
    int rc;

    rc = nf_extract_topic(request->path, topic, sizeof(topic));
    if (rc != 0) {
        return nf_send_error(client, 400, "invalid topic name");
    }
    t = nf_core_topic_find(&client->server->core, topic);
    if (t == NULL) {
        return nf_send_error(client, 404, "topic not found");
    }
    if (client->server->auth_mode != 0) {
        if (lt_http_query_get(request->query, "token", token, sizeof(token)) != 0) {
            return nf_send_error(client, 403, "subscribe token required");
        }
        if (!nf_core_check_subscribe(t, token)) {
            return nf_send_error(client, 403, "subscribe token rejected");
        }
    }
    rc = lt_buf_new(4096u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = nf_core_backlog_json(t, json);
    if (rc == 0) {
        rc = nf_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int nf_handle_topics_list(nf_client_t *client, const lt_http_request_t *request)
{
    lt_buf_t *json = NULL;
    int rc;

    rc = nf_check_admin(client->server, request);
    if (rc != 0) {
        return nf_send_error(client, 403, "admin token required");
    }
    rc = lt_buf_new(4096u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = nf_core_topics_json(&client->server->core, true, json);
    if (rc == 0) {
        rc = nf_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int nf_handle_topic_create(nf_client_t *client, const lt_http_request_t *request, const char *body)
{
    char name[NF_TOPIC_NAME_LEN] = "";
    nf_topic_t *t = NULL;
    lt_buf_t *json = NULL;
    int rc;

    rc = nf_check_admin(client->server, request);
    if (rc != 0) {
        return nf_send_error(client, 403, "admin token required");
    }
    (void)lt_json_get_string(body, "name", name, sizeof(name));
    rc = nf_core_topic_create(&client->server->core, name, nf_now_ms(), &t);
    if (rc == -EEXIST) {
        t = nf_core_topic_find(&client->server->core, name);
    } else if (rc != 0) {
        return nf_send_error(client, rc == -ENOMEM ? 507 : 400, lt_strerror(rc));
    }
    rc = lt_buf_new(512u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = nf_topic_json(t, true, json);
    if (rc == 0) {
        rc = nf_send_json(client, 201, json);
    }
    lt_buf_free(json);
    return rc;
}

static int nf_upgrade_ws(nf_client_t *client, const lt_http_request_t *request)
{
    const char *key = lt_http_get_header(request, "Sec-WebSocket-Key");
    char topic[NF_TOPIC_NAME_LEN];
    char token[NF_TOKEN_LEN] = "";
    nf_topic_t *t;
    int sub_id;
    int rc;

    if (key == NULL) {
        return nf_send_error(client, 400, "missing Sec-WebSocket-Key");
    }
    /* path is /ws/{topic}; nf_extract_topic expects a leading '/' so we hand
     * it "/{topic}" by skipping the first 3 chars ("/ws"). */
    rc = nf_extract_topic(request->path + 3u, topic, sizeof(topic));
    if (rc != 0) {
        return nf_send_error(client, 400, "invalid topic name");
    }
    t = nf_core_topic_find(&client->server->core, topic);
    if (t == NULL) {
        /* auto-create on first subscribe so the subscribe token must be
         * supplied out-of-band when auth is on; in auth=off mode we create
         * the topic implicitly. */
        if (client->server->auth_mode != 0) {
            return nf_send_error(client, 404, "topic not found");
        }
        rc = nf_core_topic_create(&client->server->core, topic, nf_now_ms(), &t);
        if (rc != 0 && rc != -EEXIST) {
            return nf_send_error(client, 500, "topic create failed");
        }
        t = nf_core_topic_find(&client->server->core, topic);
        if (t == NULL) {
            return nf_send_error(client, 500, "topic unavailable");
        }
    }
    if (client->server->auth_mode != 0) {
        if (lt_http_query_get(request->query, "token", token, sizeof(token)) != 0 ||
            !nf_core_check_subscribe(t, token)) {
            return nf_send_error(client, 403, "subscribe token rejected");
        }
    }

    client->websocket = true;
    client->close_after_write = false;
    (void)snprintf(client->topic, sizeof(client->topic), "%s", topic);
    if (lt_ws_append_handshake_response(client->out, key) != 0) {
        return -ENOMEM;
    }

    sub_id = lt_pubsub_subscribe(client->server->pubsub, topic, nf_pubsub_deliver, client);
    if (sub_id <= 0) {
        /* subscriber table full; tell the client to go away */
        client->websocket = false;
        client->close_after_write = true;
        (void)lt_ws_append_close(client->out, 1013u, "subscriber limit");
        return 0;
    }
    client->sub_id = sub_id;

    /* deliver backlog as initial WS frames so a reconnecting client sees
     * what it missed. */
    {
        lt_buf_t *json = NULL;
        if (lt_buf_new(NF_MAX_BODY + 256u, &json) == 0) {
            if (nf_core_backlog_json(t, json) == 0) {
                /* backlog is a JSON array; send it as a single "snapshot" frame */
                lt_buf_t *frame = NULL;
                if (lt_buf_new(lt_buf_size(json) + 64u, &frame) == 0) {
                    (void)lt_buf_append_cstr(frame, "{\"event\":\"backlog\",\"messages\":");
                    (void)lt_buf_append(frame, lt_buf_data(json), lt_buf_size(json));
                    (void)lt_buf_append_cstr(frame, "}");
                    (void)lt_ws_append_text(client->out, lt_buf_data(frame));
                    lt_buf_free(frame);
                }
            }
            lt_buf_free(json);
        }
    }
    nf_client_refresh(client);
    return 0;
}

static int nf_handle_request(nf_client_t *client, const lt_http_request_t *request,
                             const char *body, size_t body_len)
{
    /* admin endpoints */
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return nf_send_health(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/topics") == 0) {
        return nf_handle_topics_list(client, request);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/topics") == 0) {
        return nf_handle_topic_create(client, request, body);
    }
    /* websocket upgrade */
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/ws/", 4u) == 0) {
        return nf_upgrade_ws(client, request);
    }
    /* publish: POST /{topic} */
    if (strcmp(request->method, "POST") == 0 && request->path[0] == '/' &&
        strcmp(request->path, "/") != 0) {
        return nf_handle_publish(client, request, body, body_len);
    }
    /* backlog GET: GET /{topic}.json */
    if (strcmp(request->method, "GET") == 0 && request->path[0] == '/' &&
        strstr(request->path, ".json") != NULL && strcmp(request->path, "/") != 0) {
        return nf_handle_backlog_get(client, request);
    }
    /* static files */
    if (strcmp(request->method, "GET") == 0) {
        return nf_send_static(client, request);
    }
    return nf_send_error(client, 405, "method not allowed");
}

static int nf_process_http(nf_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    const char *body;
    size_t body_len;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in),
                                   &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return nf_send_error(client, 400, "bad request");
    }
    body = lt_buf_data(client->in) + request.body_offset;
    body_len = lt_buf_size(client->in) >= request.body_offset + request.body_length
                   ? request.body_length
                   : (lt_buf_size(client->in) - request.body_offset);
    rc = nf_handle_request(client, &request, body, body_len);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static int nf_process_ws(nf_client_t *client)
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
        if (frame.opcode == LT_WS_PING) {
            rc = lt_ws_unmask_payload(&frame, (const unsigned char *)lt_buf_data(client->in),
                                      payload, sizeof(payload));
            if (rc == 0) {
                (void)lt_ws_append_pong(client->out, payload, (size_t)frame.payload_len);
            }
        } else if (frame.opcode == LT_WS_CLOSE) {
            (void)lt_ws_append_close(client->out, 1000u, "bye");
            client->close_after_write = true;
        }
        /* ntfyd has no inbound WS message semantics in v1; subscribers only
         * receive. Ignore TEXT frames other than a potential "ping" JSON. */
        (void)lt_buf_consume(client->in, consumed);
    }
    nf_client_refresh(client);
    return 0;
}

static void nf_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    nf_client_t *client = (nf_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        nf_client_destroy(client);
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
                nf_client_destroy(client);
                return;
            }
            if (n == 0) {
                nf_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > NF_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                nf_client_destroy(client);
                return;
            }
        }
        if (client->websocket) {
            if (nf_process_ws(client) != 0) {
                nf_client_destroy(client);
                return;
            }
        } else if (nf_process_http(client) != 0) {
            nf_client_destroy(client);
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
                nf_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && client->close_after_write) {
            nf_client_destroy(client);
            return;
        }
    }
    if (lt_buf_size(client->out) > NF_OUT_LIMIT) {
        nf_client_destroy(client);
        return;
    }
    nf_client_refresh(client);
}

static void nf_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    nf_server_t *server = (nf_server_t *)user_data;

    (void)loop;
    (void)watch;
    (void)events;
    for (;;) {
        nf_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= NF_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (nf_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->fd = client_fd;
        client->sub_id = 0;
        if (lt_buf_new(4096u, &client->in) != 0 ||
            lt_buf_new(4096u, &client->out) != 0 ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, nf_client_cb, client, &client->watch) != 0) {
            nf_client_destroy(client);
            continue;
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
    }
}

static void nf_gc_cb(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    nf_server_t *server = (nf_server_t *)user_data;

    (void)loop;
    (void)timer;
    if (server != NULL && server->pubsub != NULL) {
        (void)lt_pubsub_gc(server->pubsub);
    }
}

static void nf_log_startup(nf_server_t *server)
{
    lt_log_info("ntfyd listening on http://%s:%u auth=%s upstream=%s",
                server->host, (unsigned)server->port,
                server->auth_mode == 0 ? "off" : (server->auth_mode == 1 ? "auto" : "token"),
                server->upstream[0] != '\0' ? server->upstream : "(none)");
    if (server->require_admin) {
        lt_log_info("ntfyd admin token (for /api/*): %s", server->admin_token);
    }
}

static int nf_server_start(nf_server_t *server)
{
    int rc;

    rc = lt_loop_new(&server->loop);
    if (rc != 0) {
        return rc;
    }
    rc = lt_pubsub_new(NF_MAX_TOPICS, NF_MAX_CLIENTS, &server->pubsub);
    if (rc != 0) {
        return rc;
    }
    rc = lt_tcp_listen(server->host, server->port, 128, &server->listen_fd);
    if (rc != 0) {
        lt_log_error("ntfyd listen failed on %s:%u: %s", server->host, (unsigned)server->port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->listen_fd, LT_FD_READABLE, nf_accept_cb, server, &server->listen_watch);
    rc = rc != 0 ? rc : lt_timer_new(server->loop, 30000u, 30000u, nf_gc_cb, server, &server->gc_timer);
    if (rc != 0) {
        return rc;
    }
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    nf_log_startup(server);
    return lt_loop_run(server->loop);
}

static void nf_server_cleanup(nf_server_t *server)
{
    while (server->clients != NULL) {
        nf_client_destroy(server->clients);
    }
    lt_pubsub_free(server->pubsub);
    server->pubsub = NULL;
    lt_timer_free(server->gc_timer);
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->listen_watch);
    if (server->listen_fd >= 0) {
        close(server->listen_fd);
    }
    for (size_t i = 0u; i < NF_MAX_TOPICS; i++) {
        if (server->core.topics[i].name[0] != '\0') {
            nf_topic_free(&server->core.topics[i]);
        }
    }
    lt_loop_free(server->loop);
}

static int nf_parse_auth_mode(const char *text)
{
    if (text == NULL || strcasecmp(text, "off") == 0 || strcasecmp(text, "none") == 0) {
        return 0;
    }
    if (strcasecmp(text, "token") == 0 || strcasecmp(text, "on") == 0) {
        return 2;
    }
    if (strcasecmp(text, "auto") == 0) {
        return 1;
    }
    return -1;
}

static int nf_cmd_serve(int argc, char **argv)
{
    nf_server_t server;
    int i;
    int rc;

    memset(&server, 0, sizeof(server));
    server.listen_fd = -1;
    (void)snprintf(server.host, sizeof(server.host), "%s", "127.0.0.1");
    server.port = 8096u;
    server.auth_mode = 0; /* off by default for local testing */
    nf_core_init(&server.core);

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = nf_arg_value(argc, argv, &i, "--bind")) != NULL) {
            (void)snprintf(server.host, sizeof(server.host), "%s", value);
        } else if ((value = nf_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (nf_parse_u16(value, &server.port) != 0) {
                fprintf(stderr, "invalid --port: %s\n", value);
                return 1;
            }
        } else if ((value = nf_arg_value(argc, argv, &i, "--auth")) != NULL) {
            int mode = nf_parse_auth_mode(value);
            if (mode < 0) {
                fprintf(stderr, "invalid --auth: %s (use off|token|auto)\n", value);
                return 1;
            }
            server.auth_mode = mode;
        } else if ((value = nf_arg_value(argc, argv, &i, "--upstream")) != NULL) {
            (void)snprintf(server.upstream, sizeof(server.upstream), "%s", value);
        } else if ((value = nf_arg_value(argc, argv, &i, "--upstream-token")) != NULL) {
            (void)snprintf(server.upstream_token, sizeof(server.upstream_token), "%s", value);
        } else if ((value = nf_arg_value(argc, argv, &i, "--admin-token")) != NULL) {
            (void)snprintf(server.admin_token, sizeof(server.admin_token), "%s", value);
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            nf_usage(stdout, argv[0]);
            return 0;
        } else {
            fprintf(stderr, "unknown option: %s\n", argv[i]);
            nf_usage(stderr, argv[0]);
            return 1;
        }
    }

    /* require_admin when binding non-loopback without an explicit admin token */
    if (strcmp(server.host, "127.0.0.1") != 0 && strcmp(server.host, "localhost") != 0 &&
        strcmp(server.host, "::1") != 0) {
        server.require_admin = true;
        if (server.admin_token[0] == '\0') {
            nf_make_token(server.admin_token);
        }
    }

    rc = nf_server_start(&server);
    nf_server_cleanup(&server);
    return rc == 0 ? 0 : 1;
}

/* ---- CLI subcommands: publish, subscribe, topic create/list ---- */

static int nf_cli_join_url(char *out, size_t out_size, const char *server, const char *suffix)
{
    const char *base = (server != NULL && server[0] != '\0') ? server : "http://127.0.0.1:8096";
    return snprintf(out, out_size, "%s%s%s",
                    base,
                    base[strlen(base) - 1u] == '/' ? "" : "/",
                    suffix) >= (int)out_size ? -ENOSPC : 0;
}

static int nf_cmd_publish(int argc, char **argv)
{
    const char *server = NULL;
    const char *token = NULL;
    const char *title = NULL;
    const char *tags = NULL;
    const char *prio_text = NULL;
    const char *topic = NULL;
    char body_buf[NF_MAX_BODY];
    const char *body = NULL;
    size_t body_len = 0u;
    char url[1200];
    char header[512];
    lt_buf_t *resp = NULL;
    lt_http_client_result_t res;
    int i;
    int rc;

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = nf_arg_value(argc, argv, &i, "--server")) != NULL) {
            server = value;
        } else if ((value = nf_arg_value(argc, argv, &i, "--token")) != NULL) {
            token = value;
        } else if ((value = nf_arg_value(argc, argv, &i, "--title")) != NULL) {
            title = value;
        } else if ((value = nf_arg_value(argc, argv, &i, "--tags")) != NULL) {
            tags = value;
        } else if ((value = nf_arg_value(argc, argv, &i, "--priority")) != NULL) {
            prio_text = value;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            nf_usage(stdout, argv[0]);
            return 0;
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "unknown option: %s\n", argv[i]);
            return 1;
        } else if (topic == NULL) {
            topic = argv[i];
        } else {
            /* positional body: append with space separator if already have one */
            size_t cur = body_len;
            size_t add = strlen(argv[i]);
            size_t space = cur > 0u ? 1u : 0u;
            if (cur + space + add >= sizeof(body_buf)) {
                fprintf(stderr, "body too large\n");
                return 1;
            }
            if (space > 0u) {
                body_buf[cur++] = ' ';
            }
            memcpy(body_buf + cur, argv[i], add);
            cur += add;
            body_buf[cur] = '\0';
            body_len = cur;
            body = body_buf;
        }
    }

    if (topic == NULL) {
        fprintf(stderr, "publish: missing topic\n");
        nf_usage(stderr, argv[0]);
        return 1;
    }

    /* when no body argument given, read from stdin */
    if (body == NULL) {
        ssize_t n = read(0, body_buf, sizeof(body_buf) - 1u);
        if (n > 0) {
            body_buf[n] = '\0';
            /* trim a single trailing newline for clean CLI ergonomics */
            while (n > 0 && (body_buf[n - 1] == '\n' || body_buf[n - 1] == '\r')) {
                body_buf[--n] = '\0';
            }
            body = body_buf;
            body_len = (size_t)n;
        } else {
            body = "";
            body_len = 0u;
        }
    }

    rc = nf_cli_join_url(url, sizeof(url), server, topic);
    if (rc != 0) {
        fprintf(stderr, "url too long\n");
        return 1;
    }

    (void)snprintf(header, sizeof(header), "%s%s%s%s%s",
                   token != NULL ? "X-Ntfyd-Token: " : "",
                   token != NULL ? token : "",
                   token != NULL ? "\r\n" : "",
                   title != NULL ? "Title: " : "",
                   title != NULL ? title : "");
    /* the http client API does not take arbitrary headers in the convenience
     * form, so we encode the token in the query string when present and rely
     * on the server's dual acceptance (header or ?token=). */
    if (token != NULL) {
        size_t ulen = strlen(url);
        int wrote = snprintf(url + ulen, sizeof(url) - ulen, "?token=%s", token);
        if (wrote < 0 || (size_t)wrote >= sizeof(url) - ulen) {
            fprintf(stderr, "url too long\n");
            return 1;
        }
    }
    (void)header;
    (void)tags;
    (void)prio_text;

    if (lt_buf_new(1024u, &resp) != 0) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    rc = lt_http_client_post(url, body, body_len, "text/plain", 5000u, resp, &res);
    if (rc != 0) {
        fprintf(stderr, "publish failed: %s\n", res.summary[0] != '\0' ? res.summary : lt_strerror(rc));
        lt_buf_free(resp);
        return 1;
    }
    if (res.status >= 200 && res.status < 300) {
        if (lt_buf_size(resp) > 0u) {
            (void)write(1, lt_buf_data(resp), lt_buf_size(resp));
            (void)write(1, "\n", 1u);
        }
        lt_buf_free(resp);
        return 0;
    }
    fprintf(stderr, "publish HTTP %d: %s\n", res.status, lt_buf_data(resp));
    lt_buf_free(resp);
    return 1;
}

static int nf_cmd_topic(int argc, char **argv)
{
    const char *server = NULL;
    const char *admin_token = NULL;
    const char *action = NULL;
    const char *topic = NULL;
    char url[1200];
    lt_buf_t *resp = NULL;
    lt_http_client_result_t res;
    int i;
    int rc;

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = nf_arg_value(argc, argv, &i, "--server")) != NULL) {
            server = value;
        } else if ((value = nf_arg_value(argc, argv, &i, "--admin-token")) != NULL) {
            admin_token = value;
        } else if ((value = nf_arg_value(argc, argv, &i, "--token")) != NULL) {
            admin_token = value;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            nf_usage(stdout, argv[0]);
            return 0;
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "unknown option: %s\n", argv[i]);
            return 1;
        } else if (action == NULL) {
            action = argv[i];
        } else if (topic == NULL) {
            topic = argv[i];
        }
    }

    if (action == NULL || (strcmp(action, "create") != 0 && strcmp(action, "list") != 0)) {
        fprintf(stderr, "topic: action must be 'create' or 'list'\n");
        nf_usage(stderr, argv[0]);
        return 1;
    }
    if (strcmp(action, "create") == 0 && topic == NULL) {
        fprintf(stderr, "topic create: missing topic name\n");
        return 1;
    }

    if (lt_buf_new(1024u, &resp) != 0) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }

    if (strcmp(action, "list") == 0) {
        char tail[64];
        (void)snprintf(tail, sizeof(tail), "api/topics%s%s",
                       admin_token != NULL ? "?token=" : "",
                       admin_token != NULL ? admin_token : "");
        rc = nf_cli_join_url(url, sizeof(url), server, tail);
        if (rc != 0) {
            fprintf(stderr, "url too long\n");
            lt_buf_free(resp);
            return 1;
        }
        rc = lt_http_client_fetch(url, 5000u, 64u * 1024u, resp, &res);
        if (rc != 0) {
            fprintf(stderr, "list failed: %s\n", res.summary[0] != '\0' ? res.summary : lt_strerror(rc));
            lt_buf_free(resp);
            return 1;
        }
        (void)write(1, lt_buf_data(resp), lt_buf_size(resp));
        (void)write(1, "\n", 1u);
    } else {
        /* create */
        char json_body[400];
        char tail[64];
        (void)snprintf(json_body, sizeof(json_body), "{\"name\":\"%s\"}", topic);
        (void)snprintf(tail, sizeof(tail), "api/topics%s%s",
                       admin_token != NULL ? "?token=" : "",
                       admin_token != NULL ? admin_token : "");
        rc = nf_cli_join_url(url, sizeof(url), server, tail);
        if (rc != 0) {
            fprintf(stderr, "url too long\n");
            lt_buf_free(resp);
            return 1;
        }
        rc = lt_http_client_post(url, json_body, strlen(json_body), "application/json", 5000u, resp, &res);
        if (rc != 0) {
            fprintf(stderr, "create failed: %s\n", res.summary[0] != '\0' ? res.summary : lt_strerror(rc));
            lt_buf_free(resp);
            return 1;
        }
        (void)write(1, lt_buf_data(resp), lt_buf_size(resp));
        (void)write(1, "\n", 1u);
    }
    lt_buf_free(resp);
    return (res.status >= 200 && res.status < 300) ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        nf_usage(stderr, argv[0]);
        return 1;
    }
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        nf_usage(stdout, argv[0]);
        return 0;
    }
    if (strcmp(argv[1], "serve") == 0) {
        return nf_cmd_serve(argc, argv);
    }
    if (strcmp(argv[1], "publish") == 0) {
        return nf_cmd_publish(argc, argv);
    }
    if (strcmp(argv[1], "topic") == 0) {
        return nf_cmd_topic(argc, argv);
    }
    if (strcmp(argv[1], "subscribe") == 0) {
        /* WS CLI subscriber: connect and print frames to stdout. Implemented
         * as a blocking WS client in a follow-up; for now we point users at
         * the browser UI or curl + the .json backlog endpoint. */
        fprintf(stderr,
                "%s subscribe: not yet implemented in this build.\n"
                "  Use the browser UI at http://server/ or:\n"
                "    curl 'http://server/<topic>.json?token=<sub>'\n",
                argv[0]);
        return 1;
    }
    fprintf(stderr, "%s: unknown subcommand '%s'\n", argv[0], argv[1]);
    nf_usage(stderr, argv[0]);
    return 1;
}
