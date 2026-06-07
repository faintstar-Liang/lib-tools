#include "sc_core.h"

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

#ifndef SC_WEB_ROOT
#define SC_WEB_ROOT "apps/smscodec/web"
#endif

#define SC_MAX_CLIENTS 64
#define SC_READ_LIMIT (256u * 1024u)
#define SC_OUT_LIMIT (1024u * 1024u)

typedef struct sc_client sc_client_t;

typedef struct sc_server {
    lt_loop_t *loop;
    int listen_fd;
    lt_fd_t *listen_watch;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    sc_client_t *clients;
    size_t client_count;
    char host[64];
    uint16_t port;
    char token[65];
    bool token_enabled;
} sc_server_t;

struct sc_client {
    sc_server_t *server;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    bool close_after_write;
    sc_client_t *next;
};

static void sc_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst != NULL && dst_size > 0u) {
        (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
    }
}

static const char *sc_arg_value(int argc, char **argv, int *index, const char *name)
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

static int sc_parse_u16(const char *text, uint16_t *out)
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

static void sc_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s decode-pdu HEX [--json]\n"
            "  %s encode-submit --to NUMBER --text TEXT [--smsc NUMBER] [--alphabet auto|gsm7|ucs2|8bit] [--status-report] [--json]\n"
            "  %s encode-text --text TEXT [--alphabet auto|gsm7|ucs2|8bit] [--json]\n"
            "  %s segment --text TEXT [--alphabet auto|gsm7|ucs2|8bit] [--json]\n"
            "  %s at-cmgs --to NUMBER --text TEXT [--smsc NUMBER] [--alphabet auto|gsm7|ucs2|8bit]\n"
            "  %s serve [--bind HOST] [--port N] [--token off|auto|TOKEN]\n",
            program, program, program, program, program, program);
}

static int sc_print_json_result(lt_buf_t *json, bool json_mode)
{
    char text[SC_MAX_TEXT];
    char pdu_hex[LT_SMS_MAX_PDU * 2u + 1u];
    char alphabet[32];
    int64_t segments = 0;
    int64_t units = 0;

    if (json == NULL) {
        return -EINVAL;
    }
    if (json_mode) {
        printf("%s\n", lt_buf_data(json));
        return 0;
    }
    if (lt_json_get_string(lt_buf_data(json), "pdu_hex", pdu_hex, sizeof(pdu_hex)) == 0) {
        printf("PDU: %s\n", pdu_hex);
    }
    if (lt_json_get_string(lt_buf_data(json), "text", text, sizeof(text)) == 0) {
        printf("Text: %s\n", text);
    }
    if (lt_json_get_string(lt_buf_data(json), "alphabet", alphabet, sizeof(alphabet)) == 0) {
        printf("Alphabet: %s\n", alphabet);
    }
    if (lt_json_get_int64(lt_buf_data(json), "units", &units) == 0) {
        printf("Units: %lld\n", (long long)units);
    }
    if (lt_json_get_int64(lt_buf_data(json), "segments", &segments) == 0) {
        printf("Segments: %lld\n", (long long)segments);
    }
    printf("%s\n", lt_buf_data(json));
    return 0;
}

static int sc_cli_decode_pdu(int argc, char **argv)
{
    lt_buf_t *json = NULL;
    const char *hex = NULL;
    bool json_mode = false;
    int i;
    int rc;

    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            json_mode = true;
        } else if (hex == NULL) {
            hex = argv[i];
        } else {
            return -EINVAL;
        }
    }
    if (hex == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_new(4096u, &json);
    rc = rc != 0 ? rc : sc_decode_pdu_json(hex, json);
    if (rc == 0) {
        rc = sc_print_json_result(json, json_mode);
    }
    lt_buf_free(json);
    return rc;
}

static int sc_cli_read_submit(int argc, char **argv, int start, sc_submit_request_t *request, bool *json_mode)
{
    int i;

    if (request == NULL || json_mode == NULL) {
        return -EINVAL;
    }
    memset(request, 0, sizeof(*request));
    request->alphabet = LT_SMS_ALPHABET_UNKNOWN;
    *json_mode = false;
    for (i = start; i < argc; i++) {
        const char *value;
        if ((value = sc_arg_value(argc, argv, &i, "--to")) != NULL) {
            sc_copy(request->to, sizeof(request->to), value);
        } else if ((value = sc_arg_value(argc, argv, &i, "--smsc")) != NULL) {
            sc_copy(request->smsc, sizeof(request->smsc), value);
        } else if ((value = sc_arg_value(argc, argv, &i, "--text")) != NULL) {
            sc_copy(request->text, sizeof(request->text), value);
        } else if ((value = sc_arg_value(argc, argv, &i, "--alphabet")) != NULL) {
            request->alphabet = sc_parse_alphabet(value);
        } else if (strcmp(argv[i], "--status-report") == 0) {
            request->status_report = true;
        } else if (strcmp(argv[i], "--json") == 0) {
            *json_mode = true;
        } else {
            return -EINVAL;
        }
    }
    return request->to[0] == '\0' || request->text[0] == '\0' ? -EINVAL : 0;
}

static int sc_cli_encode_submit(int argc, char **argv, bool at_mode)
{
    sc_submit_request_t request;
    lt_buf_t *json = NULL;
    bool json_mode = at_mode ? true : false;
    int rc;

    rc = sc_cli_read_submit(argc, argv, 2, &request, &json_mode);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_new(4096u, &json);
    rc = rc != 0 ? rc : (at_mode ? sc_at_cmgs_json(&request, json) : sc_encode_submit_json(&request, json));
    if (rc == 0) {
        if (at_mode && !json_mode) {
            char step1[64];
            char step2[64];
            char pdu_hex[LT_SMS_MAX_PDU * 2u + 1u];
            (void)lt_json_get_string(lt_buf_data(json), "step1", step1, sizeof(step1));
            (void)lt_json_get_string(lt_buf_data(json), "step2", step2, sizeof(step2));
            (void)lt_json_get_string(lt_buf_data(json), "pdu_hex", pdu_hex, sizeof(pdu_hex));
            printf("%s\n%s\n%s\nCtrl-Z\n", step1, step2, pdu_hex);
        } else {
            rc = sc_print_json_result(json, json_mode);
        }
    }
    lt_buf_free(json);
    return rc;
}

static int sc_cli_text_tool(int argc, char **argv, bool segment)
{
    const char *text = NULL;
    lt_sms_alphabet_t alphabet = LT_SMS_ALPHABET_UNKNOWN;
    bool json_mode = false;
    lt_buf_t *json = NULL;
    int i;
    int rc;

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = sc_arg_value(argc, argv, &i, "--text")) != NULL) {
            text = value;
        } else if ((value = sc_arg_value(argc, argv, &i, "--alphabet")) != NULL) {
            alphabet = sc_parse_alphabet(value);
        } else if (strcmp(argv[i], "--json") == 0) {
            json_mode = true;
        } else {
            return -EINVAL;
        }
    }
    if (text == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_new(4096u, &json);
    rc = rc != 0 ? rc : (segment ? sc_segment_json(text, alphabet, json) :
                          sc_encode_text_json(text, alphabet, json));
    if (rc == 0) {
        rc = sc_print_json_result(json, json_mode);
    }
    lt_buf_free(json);
    return rc;
}

static void sc_client_refresh(sc_client_t *client)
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

static void sc_client_destroy(sc_client_t *client)
{
    sc_client_t **cursor;
    sc_server_t *server;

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

static int sc_send_error(sc_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static int sc_send_json(sc_client_t *client, int status, lt_buf_t *json)
{
    int rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8",
                                          (uint64_t)lt_buf_size(json), "Cache-Control: no-store\r\n");

    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static bool sc_request_authorized(sc_client_t *client, const lt_http_request_t *request)
{
    char token[128];
    const char *header;

    if (!client->server->token_enabled) {
        return true;
    }
    header = lt_http_get_header(request, "X-Smscodec-Token");
    if (header != NULL && strcmp(header, client->server->token) == 0) {
        return true;
    }
    if (lt_http_query_get(request->query, "token", token, sizeof(token)) == 0 &&
        strcmp(token, client->server->token) == 0) {
        return true;
    }
    return false;
}

static int sc_read_file_all(const char *path, lt_buf_t *out)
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

static int sc_send_static(sc_client_t *client, const lt_http_request_t *request)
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
        lt_path_join_under_root(SC_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return sc_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(8192u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = sc_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return sc_send_error(client, 404, "file not found");
    }
    rc = lt_http_append_response_head(client->out, 200, lt_path_mime_type(path),
                                      (uint64_t)lt_buf_size(body), "Cache-Control: no-store\r\n");
    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    lt_buf_free(body);
    return rc;
}

static int sc_send_builder_json(sc_client_t *client, int (*builder)(lt_buf_t *))
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(8192u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = builder(json);
    if (rc == 0) {
        rc = sc_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int sc_json_submit_request(const char *body, sc_submit_request_t *request)
{
    char alphabet[32] = "";
    bool status = false;

    if (body == NULL || request == NULL) {
        return -EINVAL;
    }
    memset(request, 0, sizeof(*request));
    request->alphabet = LT_SMS_ALPHABET_UNKNOWN;
    (void)lt_json_get_string(body, "to", request->to, sizeof(request->to));
    (void)lt_json_get_string(body, "smsc", request->smsc, sizeof(request->smsc));
    (void)lt_json_get_string(body, "text", request->text, sizeof(request->text));
    (void)lt_json_get_string(body, "alphabet", alphabet, sizeof(alphabet));
    (void)lt_json_get_bool(body, "status_report", &status);
    request->alphabet = sc_parse_alphabet(alphabet);
    request->status_report = status;
    return request->to[0] == '\0' || request->text[0] == '\0' ? -EINVAL : 0;
}

static int sc_handle_json_call(sc_client_t *client, const char *body,
                               int (*call)(const char *, lt_sms_alphabet_t, lt_buf_t *),
                               bool needs_text)
{
    char text[SC_MAX_TEXT];
    char alphabet_text[32] = "";
    lt_sms_alphabet_t alphabet;
    lt_buf_t *json = NULL;
    int rc;

    if (body == NULL || call == NULL) {
        return sc_send_error(client, 400, "bad request");
    }
    if (needs_text) {
        if (lt_json_get_string(body, "text", text, sizeof(text)) != 0) {
            return sc_send_error(client, 400, "missing text");
        }
    } else if (lt_json_get_string(body, "pdu_hex", text, sizeof(text)) != 0 &&
               lt_json_get_string(body, "hex", text, sizeof(text)) != 0) {
        return sc_send_error(client, 400, "missing pdu_hex");
    }
    (void)lt_json_get_string(body, "alphabet", alphabet_text, sizeof(alphabet_text));
    alphabet = sc_parse_alphabet(alphabet_text);
    rc = lt_buf_new(8192u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = call(text, alphabet, json);
    if (rc == 0) {
        rc = sc_send_json(client, 200, json);
    } else {
        lt_buf_free(json);
        return sc_send_error(client, 400, lt_strerror(rc));
    }
    lt_buf_free(json);
    return rc;
}

static int sc_decode_pdu_http(const char *text, lt_sms_alphabet_t alphabet, lt_buf_t *out)
{
    (void)alphabet;
    return sc_decode_pdu_json(text, out);
}

static int sc_handle_encode_submit(sc_client_t *client, const char *body, bool at_mode)
{
    sc_submit_request_t request;
    lt_buf_t *json = NULL;
    int rc = sc_json_submit_request(body, &request);

    if (rc != 0) {
        return sc_send_error(client, 400, "missing to or text");
    }
    rc = lt_buf_new(8192u, &json);
    rc = rc != 0 ? rc : (at_mode ? sc_at_cmgs_json(&request, json) : sc_encode_submit_json(&request, json));
    if (rc == 0) {
        rc = sc_send_json(client, 200, json);
    } else {
        lt_buf_free(json);
        return sc_send_error(client, 400, lt_strerror(rc));
    }
    lt_buf_free(json);
    return rc;
}

static int sc_handle_request(sc_client_t *client, const lt_http_request_t *request, const char *body)
{
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return sc_send_builder_json(client, sc_health_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/capabilities") == 0) {
        return sc_send_builder_json(client, sc_capabilities_json);
    }
    if (strncmp(request->path, "/api/", 5u) == 0 && !sc_request_authorized(client, request)) {
        return sc_send_error(client, 403, "forbidden");
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/decode-pdu") == 0) {
        return sc_handle_json_call(client, body, sc_decode_pdu_http, false);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/encode-submit") == 0) {
        return sc_handle_encode_submit(client, body, false);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/at-cmgs") == 0) {
        return sc_handle_encode_submit(client, body, true);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/encode-text") == 0) {
        return sc_handle_json_call(client, body, sc_encode_text_json, true);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/segment") == 0) {
        return sc_handle_json_call(client, body, sc_segment_json, true);
    }
    if (strcmp(request->method, "GET") == 0) {
        return sc_send_static(client, request);
    }
    return sc_send_error(client, 405, "method not allowed");
}

static int sc_process_http(sc_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    char *body = NULL;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in), &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return sc_send_error(client, 400, "bad request");
    }
    if (request.body_length > 0u) {
        body = (char *)calloc(1u, request.body_length + 1u);
        if (body == NULL) {
            return -ENOMEM;
        }
        memcpy(body, lt_buf_data(client->in) + request.body_offset, request.body_length);
    }
    rc = sc_handle_request(client, &request, body == NULL ? "" : body);
    free(body);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static void sc_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    sc_client_t *client = (sc_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        sc_client_destroy(client);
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
                sc_client_destroy(client);
                return;
            }
            if (n == 0) {
                sc_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > SC_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                sc_client_destroy(client);
                return;
            }
        }
        if (sc_process_http(client) != 0) {
            sc_client_destroy(client);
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
                sc_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && client->close_after_write) {
            sc_client_destroy(client);
            return;
        }
    }
    if (lt_buf_size(client->out) > SC_OUT_LIMIT) {
        sc_client_destroy(client);
        return;
    }
    sc_client_refresh(client);
}

static void sc_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    sc_server_t *server = (sc_server_t *)user_data;

    (void)loop;
    (void)watch;
    (void)events;
    for (;;) {
        sc_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= SC_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (sc_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->fd = client_fd;
        if (lt_buf_new(4096u, &client->in) != 0 ||
            lt_buf_new(4096u, &client->out) != 0 ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, sc_client_cb, client, &client->watch) != 0) {
            sc_client_destroy(client);
            continue;
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
    }
}

static int sc_server_start(sc_server_t *server)
{
    int rc = lt_loop_new(&server->loop);

    if (rc != 0) {
        return rc;
    }
    rc = lt_tcp_listen(server->host, server->port, 128, &server->listen_fd);
    if (rc != 0) {
        lt_log_error("smscodec listen failed on %s:%u: %s", server->host, (unsigned)server->port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->listen_fd, LT_FD_READABLE, sc_accept_cb, server, &server->listen_watch);
    if (rc != 0) {
        return rc;
    }
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    lt_log_info("smscodec listening on http://%s:%u", server->host, (unsigned)server->port);
    if (server->token_enabled) {
        lt_log_info("smscodec token authentication is enabled");
    }
    return lt_loop_run(server->loop);
}

static void sc_server_cleanup(sc_server_t *server)
{
    while (server->clients != NULL) {
        sc_client_destroy(server->clients);
    }
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->listen_watch);
    if (server->listen_fd >= 0) {
        close(server->listen_fd);
    }
    lt_loop_free(server->loop);
}

static int sc_run_serve(int argc, char **argv)
{
    sc_server_t server;
    int i;
    int rc;

    memset(&server, 0, sizeof(server));
    server.listen_fd = -1;
    sc_copy(server.host, sizeof(server.host), "127.0.0.1");
    server.port = 8094u;
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = sc_arg_value(argc, argv, &i, "--bind")) != NULL) {
            sc_copy(server.host, sizeof(server.host), value);
        } else if ((value = sc_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (sc_parse_u16(value, &server.port) != 0) {
                return -EINVAL;
            }
        } else if ((value = sc_arg_value(argc, argv, &i, "--token")) != NULL) {
            if (strcmp(value, "off") == 0) {
                server.token_enabled = false;
                server.token[0] = '\0';
            } else if (strcmp(value, "auto") == 0) {
                server.token_enabled = true;
                if (lt_random_hex(server.token, sizeof(server.token), 16u) != 0) {
                    return -EIO;
                }
                printf("smscodec admin token: %s\n", server.token);
            } else {
                server.token_enabled = true;
                sc_copy(server.token, sizeof(server.token), value);
            }
        } else if (strcmp(argv[i], "--help") == 0) {
            sc_usage(stdout, argv[0]);
            return 0;
        } else {
            return -EINVAL;
        }
    }
    rc = sc_server_start(&server);
    sc_server_cleanup(&server);
    return rc;
}

int main(int argc, char **argv)
{
    int rc;

    if (argc < 2 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "help") == 0) {
        sc_usage(argc >= 2 ? stdout : stderr, argv[0]);
        return argc >= 2 ? 0 : 1;
    }
    if (strcmp(argv[1], "decode-pdu") == 0) {
        rc = sc_cli_decode_pdu(argc, argv);
    } else if (strcmp(argv[1], "encode-submit") == 0) {
        rc = sc_cli_encode_submit(argc, argv, false);
    } else if (strcmp(argv[1], "at-cmgs") == 0) {
        rc = sc_cli_encode_submit(argc, argv, true);
    } else if (strcmp(argv[1], "encode-text") == 0) {
        rc = sc_cli_text_tool(argc, argv, false);
    } else if (strcmp(argv[1], "segment") == 0) {
        rc = sc_cli_text_tool(argc, argv, true);
    } else if (strcmp(argv[1], "serve") == 0) {
        rc = sc_run_serve(argc, argv);
    } else {
        sc_usage(stderr, argv[0]);
        rc = -EINVAL;
    }
    if (rc != 0) {
        fprintf(stderr, "smscodec: %s\n", lt_strerror(rc));
    }
    return rc == 0 ? 0 : 1;
}
