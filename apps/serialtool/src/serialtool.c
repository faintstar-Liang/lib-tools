#include "serial_core.h"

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

#ifndef ST_WEB_ROOT
#define ST_WEB_ROOT "apps/serialtool/web"
#endif

#define ST_MAX_CLIENTS 128
#define ST_READ_LIMIT (128u * 1024u)
#define ST_OUT_LIMIT (1024u * 1024u)

typedef struct st_client st_client_t;

typedef struct st_server {
    lt_loop_t *loop;
    int listen_fd;
    lt_fd_t *listen_watch;
    lt_timer_t *reconnect_timer;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    st_manager_t manager;
    st_client_t *clients;
    size_t client_count;
    char host[64];
    uint16_t port;
    char admin_token[ST_TOKEN_LEN];
    bool require_admin;
} st_server_t;

struct st_client {
    st_server_t *server;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    bool websocket;
    bool close_after_write;
    char session_id[16];
    char token[ST_TOKEN_LEN];
    st_client_t *next;
};

typedef struct st_cli {
    lt_loop_t *loop;
    st_manager_t manager;
    st_session_t *session;
    lt_tty_state_t tty;
    lt_fd_t *serial_watch;
    lt_fd_t *stdin_watch;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    bool hex;
    bool timestamp;
    bool raw_tty;
    uint64_t dump_offset;
} st_cli_t;

static void st_print_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s list\n"
            "  %s connect <port> [--baud N] [--data-bits N] [--parity none|even|odd|mark|space]\n"
            "      [--stop-bits 1|2] [--flow none|rtscts|xonxoff|both] [--timestamp] [--hex] [--log file]\n"
            "  %s serve [--bind HOST] [--port N] [--config file] [--daemonize] [--pidfile file]\n"
            "  %s replay <capture.jsonl> --to <port> [--baud N] [--speed N]\n",
            program, program, program, program);
}

static const char *st_arg_value(int argc, char **argv, int *index, const char *prefix)
{
    const char *arg = argv[*index];
    size_t len = strlen(prefix);

    if (strncmp(arg, prefix, len) == 0 && arg[len] == '=') {
        return arg + len + 1u;
    }
    if (strcmp(arg, prefix) == 0 && *index + 1 < argc) {
        (*index)++;
        return argv[*index];
    }
    return NULL;
}

static int st_parse_int_text(const char *text, int *out_value)
{
    char *end = NULL;
    long parsed;

    if (text == NULL || out_value == NULL) {
        return -EINVAL;
    }
    errno = 0;
    parsed = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || parsed < -2147483647L || parsed > 2147483647L) {
        return -EINVAL;
    }
    *out_value = (int)parsed;
    return 0;
}

static int st_parse_config_args(int argc, char **argv, int start, lt_serial_config_t *config,
                                bool *timestamp, bool *hex, const char **log_path, const char **path)
{
    int i;

    for (i = start; i < argc; i++) {
        const char *value;

        if ((value = st_arg_value(argc, argv, &i, "--baud")) != NULL) {
            int baud;
            if (st_parse_int_text(value, &baud) != 0) {
                return -EINVAL;
            }
            config->baud = baud;
        } else if ((value = st_arg_value(argc, argv, &i, "--data-bits")) != NULL) {
            int bits;
            if (st_parse_int_text(value, &bits) != 0) {
                return -EINVAL;
            }
            config->data_bits = bits;
        } else if ((value = st_arg_value(argc, argv, &i, "--stop-bits")) != NULL) {
            int bits;
            if (st_parse_int_text(value, &bits) != 0) {
                return -EINVAL;
            }
            config->stop_bits = bits;
        } else if ((value = st_arg_value(argc, argv, &i, "--parity")) != NULL) {
            if (lt_serial_parse_parity(value, &config->parity) != 0) {
                return -EINVAL;
            }
        } else if ((value = st_arg_value(argc, argv, &i, "--flow")) != NULL) {
            if (lt_serial_parse_flow(value, &config->flow) != 0) {
                return -EINVAL;
            }
        } else if ((value = st_arg_value(argc, argv, &i, "--log")) != NULL) {
            if (log_path != NULL) {
                *log_path = value;
            }
        } else if (strcmp(argv[i], "--timestamp") == 0) {
            if (timestamp != NULL) {
                *timestamp = true;
            }
        } else if (strcmp(argv[i], "--hex") == 0) {
            if (hex != NULL) {
                *hex = true;
            }
        } else if (strcmp(argv[i], "--no-exclusive") == 0) {
            config->exclusive = false;
        } else if (argv[i][0] == '-') {
            return -ENOENT;
        } else if (path != NULL && *path == NULL) {
            *path = argv[i];
        } else {
            return -EINVAL;
        }
    }
    return 0;
}

static int st_send_json(st_client_t *client, int status, lt_buf_t *json)
{
    int rc;

    rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8",
                                      (uint64_t)lt_buf_size(json), NULL);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static int st_send_error(st_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static void st_client_refresh_events(st_client_t *client)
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

static void st_client_destroy(st_client_t *client)
{
    st_client_t **cursor;
    st_server_t *server;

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

static bool st_host_is_loopback(const char *host)
{
    return host == NULL || host[0] == '\0' || strcmp(host, "127.0.0.1") == 0 ||
           strcmp(host, "localhost") == 0 || strcmp(host, "::1") == 0;
}

static bool st_request_admin_ok(st_server_t *server, const lt_http_request_t *request)
{
    const char *header;
    char token[ST_TOKEN_LEN] = "";

    if (server == NULL || !server->require_admin) {
        return true;
    }
    header = lt_http_get_header(request, "X-Serialtool-Token");
    if (header != NULL && strcmp(header, server->admin_token) == 0) {
        return true;
    }
    if (lt_http_query_get(request->query, "token", token, sizeof(token)) == 0 &&
        strcmp(token, server->admin_token) == 0) {
        return true;
    }
    return false;
}

static int st_read_file_all(const char *path, lt_buf_t *out)
{
    int fd;
    char chunk[8192];
    struct stat st;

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

static int st_send_static(st_client_t *client, const lt_http_request_t *request)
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
        lt_path_join_under_root(ST_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return st_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(4096u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = st_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return st_send_error(client, 404, "file not found");
    }
    rc = lt_http_append_response_head(client->out, 200, lt_path_mime_type(path),
                                      (uint64_t)lt_buf_size(body), NULL);
    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    lt_buf_free(body);
    return rc;
}

static int st_send_health(st_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc;

    rc = lt_buf_new(256u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "name", "serialtool", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "version", ST_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(json, "session_count",
                                               (int64_t)client->server->manager.session_count, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(json, "admin_required", client->server->require_admin, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"capabilities\":[\"serial\",\"websocket\",\"capture\",\"replay\",\"at\",\"modbus-rtu\"]}");
    if (rc == 0) {
        rc = st_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int st_session_write(st_session_t *session, const void *data, size_t len,
                            const st_record_t **out_record)
{
    const unsigned char *bytes = (const unsigned char *)data;
    size_t total = 0u;

    if (session == NULL || session->serial == NULL || (data == NULL && len > 0u)) {
        return -EINVAL;
    }
    while (total < len) {
        ssize_t n = write(lt_serial_fd(session->serial), bytes + total, len - total);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if ((errno == EAGAIN || errno == EWOULDBLOCK) && total > 0u) {
                break;
            }
            return -errno;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
    }
    if (total == 0u && len > 0u) {
        return -EAGAIN;
    }
    return st_session_record(session, ST_RECORD_TX, data, total, out_record);
}

static void st_broadcast_json(st_server_t *server, const char *session_id, lt_buf_t *json)
{
    st_client_t *client;

    if (server == NULL || json == NULL) {
        return;
    }
    for (client = server->clients; client != NULL; client = client->next) {
        if (client->websocket && strcmp(client->session_id, session_id) == 0) {
            if (lt_buf_size(client->out) > ST_OUT_LIMIT) {
                client->close_after_write = true;
            } else {
                (void)lt_ws_append_text(client->out, lt_buf_data(json));
            }
            st_client_refresh_events(client);
        }
    }
}

static void st_broadcast_record(st_server_t *server, st_session_t *session, const st_record_t *record,
                                const char *event)
{
    lt_buf_t *json = NULL;

    if (lt_buf_new(1024u, &json) != 0) {
        return;
    }
    if (st_record_event_json(session, record, event, json) == 0) {
        st_broadcast_json(server, session->id, json);
    }
    lt_buf_free(json);
}

static void st_broadcast_status(st_server_t *server, st_session_t *session, const char *message)
{
    lt_buf_t *json = NULL;

    if (lt_buf_new(1024u, &json) != 0) {
        return;
    }
    if (st_status_event_json(session, message, json) == 0) {
        st_broadcast_json(server, session->id, json);
    }
    lt_buf_free(json);
}

static void st_session_mark_error(st_server_t *server, st_session_t *session, const char *reason)
{
    if (session == NULL) {
        return;
    }
    if (session->watch != NULL) {
        lt_fd_free(session->watch);
        session->watch = NULL;
    }
    if (session->serial != NULL) {
        lt_serial_free(session->serial);
        session->serial = NULL;
    }
    session->state = ST_SESSION_ERROR;
    (void)snprintf(session->error, sizeof(session->error), "%s", reason == NULL ? "serial error" : reason);
    st_broadcast_status(server, session, session->error);
}

static void st_serial_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    st_server_t *server = (st_server_t *)user_data;
    st_session_t *session = NULL;
    size_t i;
    char buf[4096];

    (void)loop;
    (void)watch;
    if (server == NULL) {
        return;
    }
    for (i = 0u; i < server->manager.session_count; i++) {
        if (server->manager.sessions[i].serial != NULL &&
            lt_serial_fd(server->manager.sessions[i].serial) == fd) {
            session = &server->manager.sessions[i];
            break;
        }
    }
    if (session == NULL) {
        return;
    }
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        st_session_mark_error(server, session, "serial disconnected");
        return;
    }
    if ((events & LT_FD_READABLE) == 0u) {
        return;
    }
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        const st_record_t *record = NULL;

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            st_session_mark_error(server, session, "serial read failed");
            return;
        }
        if (n == 0) {
            st_session_mark_error(server, session, "serial EOF");
            return;
        }
        if (st_session_record(session, ST_RECORD_RX, buf, (size_t)n, &record) == 0 && record != NULL) {
            st_broadcast_record(server, session, record, "rx");
        }
    }
}

static int st_server_watch_session(st_server_t *server, st_session_t *session)
{
    if (server == NULL || session == NULL || session->serial == NULL) {
        return -EINVAL;
    }
    if (session->watch != NULL) {
        return 0;
    }
    return lt_fd_watch(server->loop, lt_serial_fd(session->serial), LT_FD_READABLE,
                       st_serial_cb, server, &session->watch);
}

static void st_reconnect_cb(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    st_server_t *server = (st_server_t *)user_data;
    size_t i;

    (void)loop;
    (void)timer;
    if (server == NULL) {
        return;
    }
    for (i = 0u; i < server->manager.session_count; i++) {
        st_session_t *session = &server->manager.sessions[i];
        if (session->state == ST_SESSION_ERROR && session->serial == NULL) {
            if (st_session_open(&server->manager, session) == 0 &&
                st_server_watch_session(server, session) == 0) {
                st_broadcast_status(server, session, "serial reconnected");
            }
        }
    }
}

static int st_parse_config_json(const char *body, lt_serial_config_t *config)
{
    int64_t value;
    char text[32];

    if (body == NULL || config == NULL) {
        return -EINVAL;
    }
    if (lt_json_get_int64(body, "baud", &value) == 0) {
        config->baud = (int)value;
    }
    if (lt_json_get_int64(body, "data_bits", &value) == 0) {
        config->data_bits = (int)value;
    }
    if (lt_json_get_int64(body, "stop_bits", &value) == 0) {
        config->stop_bits = (int)value;
    }
    if (lt_json_get_string(body, "parity", text, sizeof(text)) == 0 &&
        lt_serial_parse_parity(text, &config->parity) != 0) {
        return -EINVAL;
    }
    if (lt_json_get_string(body, "flow", text, sizeof(text)) == 0 &&
        lt_serial_parse_flow(text, &config->flow) != 0) {
        return -EINVAL;
    }
    return 0;
}

static int st_send_session_created(st_client_t *client, st_session_t *session)
{
    lt_buf_t *json = NULL;
    int rc;

    rc = lt_buf_new(1024u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "session_id", session->id, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "token", session->token, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"session\":");
    rc = rc != 0 ? rc : st_session_append_json(session, true, json);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = st_send_json(client, 201, json);
    }
    lt_buf_free(json);
    return rc;
}

static int st_handle_sessions_post(st_client_t *client, const char *body)
{
    char path[LT_SERIAL_PATH_MAX] = "";
    char name[ST_MAX_NAME] = "";
    bool open_now = true;
    lt_serial_config_t config;
    st_session_t *session = NULL;
    int rc;

    lt_serial_config_default(&config);
    (void)lt_json_get_string(body, "path", path, sizeof(path));
    (void)lt_json_get_string(body, "name", name, sizeof(name));
    (void)lt_json_get_bool(body, "open", &open_now);
    rc = st_parse_config_json(body, &config);
    if (rc != 0 || path[0] == '\0') {
        return st_send_error(client, 400, "invalid session");
    }
    rc = st_session_create(&client->server->manager, path, name, &config, &session);
    if (rc != 0) {
        return st_send_error(client, rc == -EACCES ? 403 : 400, "failed to create session");
    }
    if (open_now) {
        rc = st_session_open(&client->server->manager, session);
        if (rc == 0) {
            rc = st_server_watch_session(client->server, session);
        }
        if (rc != 0) {
            session->state = ST_SESSION_ERROR;
            (void)snprintf(session->error, sizeof(session->error), "open failed: %s", lt_strerror(rc));
        }
    }
    return st_send_session_created(client, session);
}

static int st_send_manager_json(st_client_t *client, int (*fn)(const st_manager_t *, lt_buf_t *))
{
    lt_buf_t *json = NULL;
    int rc;

    rc = lt_buf_new(4096u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = fn(&client->server->manager, json);
    if (rc == 0) {
        rc = st_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int st_handle_ports(st_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc;

    rc = lt_buf_new(4096u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = st_manager_ports_json(json);
    if (rc == 0) {
        rc = st_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int st_handle_profile_post(st_client_t *client, const char *body)
{
    lt_serial_config_t config;
    lt_serial_rs485_t rs485;
    char name[ST_MAX_NAME] = "";
    bool rs485_enabled = false;
    int rc;

    lt_serial_config_default(&config);
    memset(&rs485, 0, sizeof(rs485));
    (void)lt_json_get_string(body, "name", name, sizeof(name));
    (void)lt_json_get_bool(body, "rs485", &rs485_enabled);
    rs485.enabled = rs485_enabled;
    rc = st_parse_config_json(body, &config);
    if (rc != 0 || name[0] == '\0') {
        return st_send_error(client, 400, "invalid profile");
    }
    rc = st_manager_add_profile(&client->server->manager, name, &config, &rs485);
    if (rc != 0) {
        return st_send_error(client, 400, "failed to add profile");
    }
    return st_send_manager_json(client, st_manager_profiles_json);
}

static int st_send_session_json(st_client_t *client, st_session_t *session)
{
    lt_buf_t *json = NULL;
    int rc;

    rc = lt_buf_new(8192u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = st_session_append_json(session, true, json);
    if (rc == 0) {
        rc = st_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int st_handle_session_action(st_client_t *client, const char *session_id,
                                    const char *action, const char *body)
{
    st_session_t *session = st_session_find(&client->server->manager, session_id);
    int rc = 0;

    if (session == NULL) {
        return st_send_error(client, 404, "session not found");
    }
    if (strcmp(action, "open") == 0) {
        rc = st_session_open(&client->server->manager, session);
        if (rc == 0) {
            rc = st_server_watch_session(client->server, session);
        }
        st_broadcast_status(client->server, session, rc == 0 ? "opened" : "open failed");
    } else if (strcmp(action, "close") == 0) {
        st_session_close(session, "closed");
        st_broadcast_status(client->server, session, "closed");
    } else if (strcmp(action, "reconfigure") == 0) {
        lt_serial_config_t config = session->config;
        rc = st_parse_config_json(body, &config);
        if (rc == 0 && session->serial != NULL) {
            rc = lt_serial_configure(session->serial, &config);
        }
        if (rc == 0) {
            session->config = config;
        }
        st_broadcast_status(client->server, session, rc == 0 ? "reconfigured" : "reconfigure failed");
    } else if (strcmp(action, "send") == 0) {
        char text[ST_MAX_RECORD_DATA] = "";
        char hex[ST_MAX_RECORD_DATA * 2u + 1u] = "";
        char b64[ST_B64_MAX] = "";
        unsigned char data[ST_MAX_RECORD_DATA];
        size_t len = 0u;
        const st_record_t *record = NULL;

        if (lt_json_get_string(body, "text", text, sizeof(text)) == 0) {
            memcpy(data, text, strlen(text));
            len = strlen(text);
        } else if (lt_json_get_string(body, "hex", hex, sizeof(hex)) == 0) {
            rc = lt_hex_decode(hex, data, sizeof(data), &len);
        } else if (lt_json_get_string(body, "data_b64", b64, sizeof(b64)) == 0) {
            rc = lt_base64_decode(b64, data, sizeof(data), &len);
        } else {
            rc = -EINVAL;
        }
        if (rc == 0) {
            rc = st_session_write(session, data, len, &record);
        }
        if (rc == 0 && record != NULL) {
            st_broadcast_record(client->server, session, record, "tx");
        }
    } else if (strcmp(action, "break") == 0) {
        rc = session->serial == NULL ? -ENOTCONN : lt_serial_send_break(session->serial, 250);
    } else if (strcmp(action, "flush") == 0) {
        rc = session->serial == NULL ? -ENOTCONN : lt_serial_flush(session->serial, true, true);
    } else if (strcmp(action, "capture/start") == 0) {
        char path[512] = "";
        (void)lt_json_get_string(body, "path", path, sizeof(path));
        rc = st_session_capture_start(session, path);
        st_broadcast_status(client->server, session, rc == 0 ? "capture started" : "capture failed");
    } else if (strcmp(action, "capture/stop") == 0) {
        rc = st_session_capture_stop(session);
        st_broadcast_status(client->server, session, "capture stopped");
    } else {
        return st_send_error(client, 404, "unknown action");
    }
    if (rc != 0) {
        return st_send_error(client, 400, lt_strerror(rc));
    }
    return st_send_session_json(client, session);
}

static int st_upgrade_ws(st_client_t *client, const lt_http_request_t *request)
{
    const char *key = lt_http_get_header(request, "Sec-WebSocket-Key");
    const char *session_id = request->path + strlen("/ws/sessions/");
    char token[ST_TOKEN_LEN] = "";
    st_session_t *session;

    if (key == NULL || lt_http_query_get(request->query, "token", token, sizeof(token)) != 0) {
        return st_send_error(client, 400, "missing websocket token");
    }
    session = st_session_find(&client->server->manager, session_id);
    if (session == NULL || (strcmp(token, session->token) != 0 &&
                            strcmp(token, client->server->admin_token) != 0)) {
        return st_send_error(client, 403, "session token rejected");
    }
    client->websocket = true;
    client->close_after_write = false;
    (void)snprintf(client->session_id, sizeof(client->session_id), "%s", session_id);
    (void)snprintf(client->token, sizeof(client->token), "%s", token);
    return lt_ws_append_handshake_response(client->out, key);
}

static int st_handle_request(st_client_t *client, const lt_http_request_t *request, const char *body)
{
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return st_send_health(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/ports") == 0) {
        return st_handle_ports(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/profiles") == 0) {
        return st_send_manager_json(client, st_manager_profiles_json);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/profiles") == 0) {
        if (!st_request_admin_ok(client->server, request)) {
            return st_send_error(client, 403, "admin token required");
        }
        return st_handle_profile_post(client, body);
    }
    if (strcmp(request->method, "DELETE") == 0 && strncmp(request->path, "/api/profiles/", 14u) == 0) {
        char name[ST_MAX_NAME];
        int rc;

        if (!st_request_admin_ok(client->server, request)) {
            return st_send_error(client, 403, "admin token required");
        }
        rc = lt_http_url_decode(request->path + 14u, name, sizeof(name));
        if (rc != 0) {
            return st_send_error(client, 400, "bad profile name");
        }
        rc = st_manager_delete_profile(&client->server->manager, name);
        if (rc != 0) {
            return st_send_error(client, rc == -ENOENT ? 404 : 400, "profile not found");
        }
        return st_send_manager_json(client, st_manager_profiles_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/sessions") == 0) {
        return st_send_manager_json(client, st_manager_sessions_json);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/sessions") == 0) {
        if (!st_request_admin_ok(client->server, request)) {
            return st_send_error(client, 403, "admin token required");
        }
        return st_handle_sessions_post(client, body);
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/api/sessions/", 14u) == 0) {
        st_session_t *session;
        const char *id = request->path + 14u;
        session = st_session_find(&client->server->manager, id);
        if (session == NULL) {
            return st_send_error(client, 404, "session not found");
        }
        return st_send_session_json(client, session);
    }
    if (strcmp(request->method, "POST") == 0 && strncmp(request->path, "/api/sessions/", 14u) == 0) {
        const char *rest = request->path + 14u;
        const char *slash = strchr(rest, '/');
        char id[16];
        char action[64];
        size_t id_len;

        if (!st_request_admin_ok(client->server, request)) {
            return st_send_error(client, 403, "admin token required");
        }
        if (slash == NULL) {
            return st_send_error(client, 404, "missing action");
        }
        id_len = (size_t)(slash - rest);
        if (id_len == 0u || id_len >= sizeof(id) ||
            snprintf(id, sizeof(id), "%.*s", (int)id_len, rest) >= (int)sizeof(id) ||
            snprintf(action, sizeof(action), "%s", slash + 1u) >= (int)sizeof(action)) {
            return st_send_error(client, 400, "bad session action");
        }
        return st_handle_session_action(client, id, action, body);
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/ws/sessions/", 13u) == 0) {
        return st_upgrade_ws(client, request);
    }
    if (strcmp(request->method, "GET") == 0) {
        return st_send_static(client, request);
    }
    return st_send_error(client, 405, "method not allowed");
}

static void st_ws_send_snapshot(st_client_t *client, st_session_t *session)
{
    lt_buf_t *json = NULL;

    if (lt_buf_new(8192u, &json) != 0) {
        return;
    }
    if (lt_buf_append_cstr(json, "{") == 0 &&
        lt_json_append_key_string(json, "event", "snapshot", false) == 0 &&
        lt_buf_append_cstr(json, ",\"session\":") == 0 &&
        st_session_append_json(session, true, json) == 0 &&
        lt_buf_append_cstr(json, "}") == 0) {
        (void)lt_ws_append_text(client->out, lt_buf_data(json));
    }
    lt_buf_free(json);
}

static void st_handle_ws_text(st_client_t *client, const char *text)
{
    char event[64] = "";
    st_session_t *session = st_session_find(&client->server->manager, client->session_id);

    if (session == NULL || lt_json_get_string(text, "event", event, sizeof(event)) != 0) {
        return;
    }
    if (strcmp(event, "attach") == 0) {
        st_ws_send_snapshot(client, session);
    } else if (strcmp(event, "send_text") == 0 || strcmp(event, "send_hex") == 0 || strcmp(event, "send_b64") == 0) {
        const st_record_t *record = NULL;
        char field[ST_MAX_RECORD_DATA * 2u + 1u] = "";
        unsigned char data[ST_MAX_RECORD_DATA];
        size_t len = 0u;
        int rc;

        if (strcmp(event, "send_text") == 0) {
            rc = lt_json_get_string(text, "text", field, sizeof(field));
            if (rc == 0) {
                len = strlen(field);
                memcpy(data, field, len);
            }
        } else if (strcmp(event, "send_hex") == 0) {
            rc = lt_json_get_string(text, "hex", field, sizeof(field));
            rc = rc == 0 ? lt_hex_decode(field, data, sizeof(data), &len) : rc;
        } else {
            rc = lt_json_get_string(text, "data_b64", field, sizeof(field));
            rc = rc == 0 ? lt_base64_decode(field, data, sizeof(data), &len) : rc;
        }
        if (rc == 0 && st_session_write(session, data, len, &record) == 0 && record != NULL) {
            st_broadcast_record(client->server, session, record, "tx");
        }
    } else if (strcmp(event, "set_control") == 0) {
        char line[16] = "";
        bool value = false;
        if (session->serial != NULL &&
            lt_json_get_string(text, "line", line, sizeof(line)) == 0 &&
            lt_json_get_bool(text, "value", &value) == 0) {
            if (strcmp(line, "dtr") == 0) {
                (void)lt_serial_set_dtr(session->serial, value);
            } else if (strcmp(line, "rts") == 0) {
                (void)lt_serial_set_rts(session->serial, value);
            }
            st_broadcast_status(client->server, session, "control changed");
        }
    } else if (strcmp(event, "reconfigure") == 0) {
        lt_serial_config_t config = session->config;
        if (st_parse_config_json(text, &config) == 0 &&
            (session->serial == NULL || lt_serial_configure(session->serial, &config) == 0)) {
            session->config = config;
            st_broadcast_status(client->server, session, "reconfigured");
        }
    } else if (strcmp(event, "macro_run") == 0) {
        char name[ST_MAX_NAME] = "";
        const st_macro_t *macro;
        const st_record_t *record = NULL;
        if (lt_json_get_string(text, "name", name, sizeof(name)) == 0 &&
            (macro = st_manager_find_macro(&client->server->manager, name)) != NULL &&
            st_session_write(session, macro->data, macro->len, &record) == 0 && record != NULL) {
            st_broadcast_record(client->server, session, record, "tx");
        }
    } else if (strcmp(event, "capture") == 0) {
        bool enabled = false;
        char path[512] = "";
        (void)lt_json_get_bool(text, "enabled", &enabled);
        if (enabled) {
            (void)lt_json_get_string(text, "path", path, sizeof(path));
            if (st_session_capture_start(session, path) == 0) {
                st_broadcast_status(client->server, session, "capture started");
            }
        } else {
            (void)st_session_capture_stop(session);
            st_broadcast_status(client->server, session, "capture stopped");
        }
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

static int st_process_ws(st_client_t *client)
{
    while (lt_buf_size(client->in) > 0u) {
        lt_ws_frame_t frame;
        size_t consumed = 0u;
        unsigned char payload[8192];
        size_t payload_len = 0u;
        int rc = lt_ws_parse_frame((const unsigned char *)lt_buf_data(client->in), lt_buf_size(client->in),
                                   &frame, &consumed);
        if (rc == -EAGAIN) {
            return 0;
        }
        if (rc != 0 || frame.payload_len > sizeof(payload) - 1u) {
            return -EINVAL;
        }
        rc = lt_ws_copy_payload(&frame, (const unsigned char *)lt_buf_data(client->in),
                                payload, sizeof(payload) - 1u, &payload_len);
        if (rc != 0) {
            return rc;
        }
        payload[payload_len] = '\0';
        if (frame.opcode == LT_WS_TEXT) {
            st_handle_ws_text(client, (const char *)payload);
        } else if (frame.opcode == LT_WS_BINARY) {
            st_session_t *session = st_session_find(&client->server->manager, client->session_id);
            const st_record_t *record = NULL;
            if (session != NULL &&
                st_session_write(session, payload, payload_len, &record) == 0 && record != NULL) {
                st_broadcast_record(client->server, session, record, "tx");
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

static int st_process_http(st_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    const char *body;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in), &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return st_send_error(client, 400, "bad request");
    }
    body = lt_buf_data(client->in) + request.body_offset;
    rc = st_handle_request(client, &request, body);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static void st_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    st_client_t *client = (st_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        st_client_destroy(client);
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
                st_client_destroy(client);
                return;
            }
            if (n == 0) {
                st_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > ST_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                st_client_destroy(client);
                return;
            }
        }
        if (client->websocket) {
            if (st_process_ws(client) != 0) {
                st_client_destroy(client);
                return;
            }
        } else if (st_process_http(client) != 0) {
            st_client_destroy(client);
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
                st_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && client->close_after_write) {
            st_client_destroy(client);
            return;
        }
    }
    st_client_refresh_events(client);
}

static void st_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    st_server_t *server = (st_server_t *)user_data;

    (void)loop;
    (void)watch;
    (void)events;
    for (;;) {
        st_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= ST_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (st_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->fd = client_fd;
        if (lt_buf_new(4096u, &client->in) != 0 || lt_buf_new(4096u, &client->out) != 0 ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, st_client_cb, client, &client->watch) != 0) {
            st_client_destroy(client);
            continue;
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
    }
}

static int st_server_load_config(st_server_t *server, const char *config_path)
{
    lt_config_t *config = NULL;
    const char *value;
    int port;

    if (server == NULL || config_path == NULL) {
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
    if (lt_config_get_string(config, "server", "admin_token", &value) == 0) {
        (void)snprintf(server->admin_token, sizeof(server->admin_token), "%s", value);
    }
    lt_config_free(config);
    return 0;
}

static int st_server_start(st_server_t *server)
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
    rc = lt_fd_watch(server->loop, server->listen_fd, LT_FD_READABLE, st_accept_cb,
                     server, &server->listen_watch);
    if (rc != 0) {
        lt_log_error("failed to watch listen fd: %s", lt_strerror(rc));
        return rc;
    }
    (void)lt_timer_new(server->loop, 2000u, 2000u, st_reconnect_cb, server, &server->reconnect_timer);
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    lt_log_info("serialtool listening on http://%s:%u", server->host, (unsigned)server->port);
    if (server->require_admin) {
        printf("serialtool admin token: %s\n", server->admin_token);
        fflush(stdout);
    }
    return lt_loop_run(server->loop);
}

static void st_server_cleanup(st_server_t *server)
{
    while (server->clients != NULL) {
        st_client_destroy(server->clients);
    }
    st_manager_close(&server->manager);
    lt_timer_free(server->reconnect_timer);
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->listen_watch);
    if (server->listen_fd >= 0) {
        close(server->listen_fd);
    }
    lt_loop_free(server->loop);
}

static void st_cli_print_record(st_cli_t *cli, const st_record_t *record)
{
    if (cli->timestamp) {
        char ts[40];
        if (lt_time_format_iso8601_ms(record->time_wall_ms, ts, sizeof(ts)) == 0) {
            fprintf(stdout, "\n[%s %s %llu] ", ts, st_record_direction_name(record->direction),
                    (unsigned long long)record->seq);
        }
    }
    if (cli->hex) {
        size_t offset = 0u;
        while (offset < record->len) {
            char line[96];
            size_t chunk = record->len - offset > 16u ? 16u : record->len - offset;
            if (lt_hex_dump_line(record->data + offset, chunk, cli->dump_offset + offset,
                                 line, sizeof(line)) == 0) {
                fprintf(stdout, "%s\n", line);
            }
            offset += chunk;
        }
        cli->dump_offset += record->len;
    } else {
        (void)write(STDOUT_FILENO, record->data, record->len);
    }
    if (record->decoded[0] != '\0') {
        fprintf(stdout, "\n[%s]\n", record->decoded);
    }
    fflush(stdout);
}

static void st_cli_command(st_cli_t *cli)
{
    char line[128];

    if (cli->raw_tty) {
        (void)lt_tty_restore(&cli->tty);
    }
    fprintf(stderr, "\nserialtool> ");
    fflush(stderr);
    if (fgets(line, sizeof(line), stdin) == NULL) {
        lt_loop_stop(cli->loop);
        return;
    }
    if (strcmp(line, "q\n") == 0 || strcmp(line, "quit\n") == 0) {
        lt_loop_stop(cli->loop);
    } else if (strcmp(line, "hex\n") == 0) {
        cli->hex = true;
    } else if (strcmp(line, "text\n") == 0) {
        cli->hex = false;
    } else if (strcmp(line, "break\n") == 0 && cli->session->serial != NULL) {
        (void)lt_serial_send_break(cli->session->serial, 250);
    } else if (strncmp(line, "dtr ", 4u) == 0 && cli->session->serial != NULL) {
        (void)lt_serial_set_dtr(cli->session->serial, atoi(line + 4) != 0);
    } else if (strncmp(line, "rts ", 4u) == 0 && cli->session->serial != NULL) {
        (void)lt_serial_set_rts(cli->session->serial, atoi(line + 4) != 0);
    } else {
        fprintf(stderr, "commands: q, hex, text, break, dtr 0|1, rts 0|1\n");
    }
    if (cli->raw_tty) {
        (void)lt_tty_raw(STDIN_FILENO, &cli->tty);
    }
}

static void st_cli_serial_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    st_cli_t *cli = (st_cli_t *)user_data;
    char buf[4096];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        lt_loop_stop(cli->loop);
        return;
    }
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        const st_record_t *record = NULL;
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            lt_loop_stop(cli->loop);
            return;
        }
        if (n == 0) {
            lt_loop_stop(cli->loop);
            return;
        }
        if (st_session_record(cli->session, ST_RECORD_RX, buf, (size_t)n, &record) == 0 && record != NULL) {
            st_cli_print_record(cli, record);
        }
    }
}

static void st_cli_stdin_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    st_cli_t *cli = (st_cli_t *)user_data;
    unsigned char buf[1024];
    size_t i;

    (void)loop;
    (void)watch;
    if ((events & LT_FD_READABLE) == 0u) {
        return;
    }
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            lt_loop_stop(cli->loop);
            return;
        }
        if (n == 0) {
            lt_loop_stop(cli->loop);
            return;
        }
        for (i = 0u; i < (size_t)n; i++) {
            const st_record_t *record = NULL;
            if (buf[i] == 0x1du) {
                st_cli_command(cli);
            } else if (st_session_write(cli->session, &buf[i], 1u, &record) != 0) {
                lt_loop_stop(cli->loop);
                return;
            }
        }
    }
}

static int st_cmd_list(void)
{
    char paths[128][LT_SERIAL_PATH_MAX];
    size_t count = 0u;
    size_t i;
    int rc = lt_serial_list(paths, sizeof(paths) / sizeof(paths[0]), &count);

    if (rc != 0 && rc != -ENOSPC) {
        fprintf(stderr, "list failed: %s\n", lt_strerror(rc));
        return 1;
    }
    for (i = 0u; i < count; i++) {
        puts(paths[i]);
    }
    return 0;
}

static int st_cmd_connect(int argc, char **argv)
{
    st_cli_t cli;
    lt_serial_config_t config;
    const char *path = NULL;
    const char *log_path = NULL;
    int rc;

    memset(&cli, 0, sizeof(cli));
    lt_tty_state_init(&cli.tty);
    lt_serial_config_default(&config);
    rc = st_parse_config_args(argc, argv, 2, &config, &cli.timestamp, &cli.hex, &log_path, &path);
    if (rc != 0 || path == NULL) {
        st_print_usage(stderr, argv[0]);
        return 1;
    }
    st_manager_init(&cli.manager);
    rc = st_session_create(&cli.manager, path, "cli", &config, &cli.session);
    if (rc != 0) {
        fprintf(stderr, "create session failed: %s\n", lt_strerror(rc));
        st_manager_close(&cli.manager);
        return 1;
    }
    if (log_path != NULL && st_session_capture_start(cli.session, log_path) != 0) {
        fprintf(stderr, "warning: failed to open capture log\n");
    }
    rc = st_session_open(&cli.manager, cli.session);
    if (rc != 0) {
        fprintf(stderr, "open %s failed: %s\n", path, lt_strerror(rc));
        st_manager_close(&cli.manager);
        return 1;
    }
    rc = lt_loop_new(&cli.loop);
    if (rc != 0) {
        st_manager_close(&cli.manager);
        return 1;
    }
    if (isatty(STDIN_FILENO)) {
        cli.raw_tty = lt_tty_raw(STDIN_FILENO, &cli.tty) == 0;
    }
    (void)lt_daemon_install_stop_signals(cli.loop, &cli.sigint_watch, &cli.sigterm_watch);
    rc = lt_fd_watch(cli.loop, lt_serial_fd(cli.session->serial), LT_FD_READABLE,
                     st_cli_serial_cb, &cli, &cli.serial_watch);
    rc = rc != 0 ? rc : lt_fd_watch(cli.loop, STDIN_FILENO, LT_FD_READABLE,
                                    st_cli_stdin_cb, &cli, &cli.stdin_watch);
    if (rc == 0) {
        fprintf(stderr, "connected to %s at %d %d%s%d, Ctrl+] for commands\n",
                path, config.baud, config.data_bits, lt_serial_parity_name(config.parity), config.stop_bits);
        rc = lt_loop_run(cli.loop);
    }
    if (cli.raw_tty) {
        (void)lt_tty_restore(&cli.tty);
    }
    lt_signal_free(cli.sigint_watch);
    lt_signal_free(cli.sigterm_watch);
    lt_fd_free(cli.serial_watch);
    lt_fd_free(cli.stdin_watch);
    lt_loop_free(cli.loop);
    st_manager_close(&cli.manager);
    return rc == 0 ? 0 : 1;
}

static int st_replay_extract_b64(const char *line, char *out, size_t out_size)
{
    return lt_json_get_string(line, "data_b64", out, out_size);
}

static int st_cmd_replay(int argc, char **argv)
{
    const char *capture = NULL;
    const char *to = NULL;
    lt_serial_config_t config;
    FILE *file;
    lt_serial_t *serial = NULL;
    char line[4096];
    int i;
    int rc;

    lt_serial_config_default(&config);
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = st_arg_value(argc, argv, &i, "--to")) != NULL) {
            to = value;
        } else if ((value = st_arg_value(argc, argv, &i, "--baud")) != NULL) {
            if (st_parse_int_text(value, &config.baud) != 0) {
                return 1;
            }
        } else if ((value = st_arg_value(argc, argv, &i, "--speed")) != NULL) {
            (void)value;
        } else if (argv[i][0] != '-' && capture == NULL) {
            capture = argv[i];
        } else {
            return 1;
        }
    }
    if (capture == NULL || to == NULL) {
        st_print_usage(stderr, argv[0]);
        return 1;
    }
    file = fopen(capture, "r");
    if (file == NULL) {
        fprintf(stderr, "open capture failed: %s\n", strerror(errno));
        return 1;
    }
    rc = lt_serial_open(to, &config, &serial);
    if (rc != 0) {
        fprintf(stderr, "open %s failed: %s\n", to, lt_strerror(rc));
        fclose(file);
        return 1;
    }
    while (fgets(line, sizeof(line), file) != NULL) {
        char b64[ST_B64_MAX];
        unsigned char data[ST_MAX_RECORD_DATA];
        size_t len = 0u;
        size_t written = 0u;
        if (st_replay_extract_b64(line, b64, sizeof(b64)) != 0 ||
            lt_base64_decode(b64, data, sizeof(data), &len) != 0) {
            continue;
        }
        while (written < len) {
            ssize_t n = write(lt_serial_fd(serial), data + written, len - written);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    usleep(1000);
                    continue;
                }
                break;
            }
            written += (size_t)n;
        }
    }
    lt_serial_free(serial);
    fclose(file);
    return 0;
}

static int st_cmd_serve(int argc, char **argv)
{
    st_server_t server;
    lt_pidfile_t *pidfile = NULL;
    const char *config_path = NULL;
    const char *pidfile_path = NULL;
    bool daemonize = false;
    int port = 8082;
    int i;
    int rc;

    memset(&server, 0, sizeof(server));
    server.listen_fd = -1;
    (void)snprintf(server.host, sizeof(server.host), "%s", "127.0.0.1");
    server.port = 8082u;
    st_make_token(server.admin_token);
    st_manager_init(&server.manager);

    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = st_arg_value(argc, argv, &i, "--bind")) != NULL) {
            (void)snprintf(server.host, sizeof(server.host), "%s", value);
        } else if ((value = st_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (st_parse_int_text(value, &port) != 0 || port <= 0 || port > 65535) {
                return 1;
            }
            server.port = (uint16_t)port;
        } else if ((value = st_arg_value(argc, argv, &i, "--config")) != NULL) {
            config_path = value;
        } else if ((value = st_arg_value(argc, argv, &i, "--pidfile")) != NULL) {
            pidfile_path = value;
        } else if (strcmp(argv[i], "--daemonize") == 0) {
            daemonize = true;
        } else {
            st_print_usage(stderr, argv[0]);
            return 1;
        }
    }
    (void)st_server_load_config(&server, config_path);
    server.require_admin = !st_host_is_loopback(server.host);
    if (daemonize || pidfile_path != NULL) {
        lt_daemon_options_t options;
        memset(&options, 0, sizeof(options));
        options.foreground = !daemonize;
        options.pidfile = pidfile_path;
        options.work_dir = NULL;
        options.umask_value = 022;
        options.close_stdio = daemonize;
        rc = lt_daemon_apply(&options, &pidfile);
        if (rc != 0) {
            fprintf(stderr, "daemon setup failed: %s\n", lt_strerror(rc));
            st_manager_close(&server.manager);
            return 1;
        }
    }
    rc = st_server_start(&server);
    st_server_cleanup(&server);
    lt_pidfile_free(pidfile);
    return rc == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        st_print_usage(argc > 0 ? stdout : stderr, argc > 0 ? argv[0] : "serialtool");
        return argc < 2 ? 1 : 0;
    }
    if (strcmp(argv[1], "list") == 0) {
        return st_cmd_list();
    }
    if (strcmp(argv[1], "connect") == 0) {
        return st_cmd_connect(argc, argv);
    }
    if (strcmp(argv[1], "serve") == 0) {
        return st_cmd_serve(argc, argv);
    }
    if (strcmp(argv[1], "replay") == 0) {
        return st_cmd_replay(argc, argv);
    }
    st_print_usage(stderr, argv[0]);
    return 1;
}
