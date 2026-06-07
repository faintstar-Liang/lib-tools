#include "np_core.h"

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

#ifndef NP_WEB_ROOT
#define NP_WEB_ROOT "apps/netprobe/web"
#endif

#define NP_MAX_CLIENTS 128
#define NP_READ_LIMIT (512u * 1024u)
#define NP_OUT_LIMIT (2u * 1024u * 1024u)

typedef struct np_client np_client_t;

typedef struct np_server {
    lt_loop_t *loop;
    int listen_fd;
    lt_fd_t *listen_watch;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    np_client_t *clients;
    size_t client_count;
    np_core_t core;
    char host[64];
    uint16_t port;
    char token[65];
    bool token_enabled;
} np_server_t;

struct np_client {
    np_server_t *server;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    bool websocket;
    bool close_after_write;
    np_client_t *next;
};

static void np_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s ping TARGET [--count N] [--timeout N] [--method icmp|tcp] [--port N] [--json]\n"
            "  %s trace TARGET [--method udp|icmp|tcp] [--port N] [--max-hops N] [--json]\n"
            "  %s mtr TARGET [--method udp|icmp|tcp] [--rounds N] [--json]\n"
            "  %s dns NAME [--type A|AAAA|CNAME|MX|TXT|NS|PTR|SRV] [--server IP] [--tcp] [--json]\n"
            "  %s tcp HOST:PORT [--count N] [--timeout N] [--banner] [--json]\n"
            "  %s udp HOST:PORT [--payload hex:...] [--timeout N] [--json]\n"
            "  %s http URL [--method GET|HEAD] [--body-limit N] [--json]\n"
            "  %s tls HOST:PORT [--sni NAME] [--alpn LIST] [--json]\n"
            "  %s discover CIDR [--ports LIST] [--json]\n"
            "  %s scan TARGET [--ports LIST] [--connect-timeout N] [--json]\n"
            "  %s pmtu TARGET [--json]\n"
            "  %s rdns IP [--server IP] [--json]\n"
            "  %s whois NAME [--server HOST] [--body-limit N] [--json]\n"
            "  %s perf server [--bind HOST] [--port N]\n"
            "  %s perf client HOST [--port N] [--duration N] [--json]\n"
            "  %s serve [--bind HOST] [--port N] [--token off|auto|TOKEN]\n",
            program, program, program, program, program, program, program, program,
            program, program, program, program, program, program, program, program);
}

static const char *np_arg_value(int argc, char **argv, int *index, const char *name)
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

static int np_parse_u16(const char *text, uint16_t *out)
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

static void np_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
}

static int np_append_option_prefix(lt_buf_t *buf, bool *comma)
{
    int rc = 0;

    if (*comma) {
        rc = lt_buf_append_cstr(buf, ",");
    }
    *comma = true;
    return rc;
}

static int np_append_option_string(lt_buf_t *buf, bool *comma, const char *key, const char *value)
{
    int rc = np_append_option_prefix(buf, comma);

    rc = rc != 0 ? rc : lt_json_append_key_string(buf, key, value, false);
    return rc;
}

static int np_append_option_int(lt_buf_t *buf, bool *comma, const char *key, int64_t value)
{
    int rc = np_append_option_prefix(buf, comma);

    rc = rc != 0 ? rc : lt_json_append_key_int(buf, key, value, false);
    return rc;
}

static int np_append_option_bool(lt_buf_t *buf, bool *comma, const char *key, bool value)
{
    int rc = np_append_option_prefix(buf, comma);

    rc = rc != 0 ? rc : lt_json_append_key_bool(buf, key, value, false);
    return rc;
}

static int np_cli_build_options(int argc, char **argv, int start, const char *command,
                                bool *out_json, lt_buf_t **out_options)
{
    lt_buf_t *buf = NULL;
    bool comma = false;
    int i;
    int rc;

    if (out_json == NULL || out_options == NULL) {
        return -EINVAL;
    }
    *out_json = false;
    *out_options = NULL;
    rc = lt_buf_new(512u, &buf);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(buf, "{");
    for (i = start; rc == 0 && i < argc; i++) {
        const char *value;
        if (strcmp(argv[i], "--json") == 0) {
            *out_json = true;
        } else if ((value = np_arg_value(argc, argv, &i, "--count")) != NULL ||
                   (value = np_arg_value(argc, argv, &i, "--rounds")) != NULL) {
            rc = np_append_option_int(buf, &comma, "count", strtoll(value, NULL, 10));
        } else if ((value = np_arg_value(argc, argv, &i, "--timeout")) != NULL ||
                   (value = np_arg_value(argc, argv, &i, "--timeout-ms")) != NULL) {
            rc = np_append_option_int(buf, &comma, "timeout_ms", strtoll(value, NULL, 10));
        } else if ((value = np_arg_value(argc, argv, &i, "--connect-timeout")) != NULL) {
            rc = np_append_option_int(buf, &comma, "connect_timeout_ms", strtoll(value, NULL, 10));
        } else if ((value = np_arg_value(argc, argv, &i, "--method")) != NULL) {
            rc = np_append_option_string(buf, &comma, "method", value);
        } else if ((value = np_arg_value(argc, argv, &i, "--type")) != NULL) {
            rc = np_append_option_string(buf, &comma, "type", value);
        } else if ((value = np_arg_value(argc, argv, &i, "--server")) != NULL) {
            rc = np_append_option_string(buf, &comma, "server", value);
        } else if ((value = np_arg_value(argc, argv, &i, "--port")) != NULL) {
            rc = np_append_option_int(buf, &comma, "port", strtoll(value, NULL, 10));
        } else if ((value = np_arg_value(argc, argv, &i, "--max-hops")) != NULL) {
            rc = np_append_option_int(buf, &comma, "max_hops", strtoll(value, NULL, 10));
        } else if ((value = np_arg_value(argc, argv, &i, "--ports")) != NULL) {
            rc = np_append_option_string(buf, &comma, "ports", value);
        } else if ((value = np_arg_value(argc, argv, &i, "--body-limit")) != NULL) {
            rc = np_append_option_int(buf, &comma, "body_limit", strtoll(value, NULL, 10));
        } else if ((value = np_arg_value(argc, argv, &i, "--sni")) != NULL) {
            rc = np_append_option_string(buf, &comma, "sni", value);
        } else if ((value = np_arg_value(argc, argv, &i, "--alpn")) != NULL) {
            rc = np_append_option_string(buf, &comma, "alpn", value);
        } else if ((value = np_arg_value(argc, argv, &i, "--payload")) != NULL) {
            if (strncmp(value, "hex:", 4u) == 0) {
                value += 4u;
            }
            rc = np_append_option_string(buf, &comma, "payload_hex", value);
        } else if ((value = np_arg_value(argc, argv, &i, "--family")) != NULL) {
            if (strcmp(value, "4") == 0) {
                rc = np_append_option_int(buf, &comma, "family", 4);
            } else if (strcmp(value, "6") == 0) {
                rc = np_append_option_int(buf, &comma, "family", 6);
            }
        } else if (strcmp(argv[i], "--tcp") == 0) {
            rc = np_append_option_bool(buf, &comma, "tcp", true);
        } else if (strcmp(argv[i], "--banner") == 0) {
            rc = np_append_option_bool(buf, &comma, "banner", true);
        } else if (strcmp(argv[i], "--interval") == 0 || strcmp(argv[i], "--size") == 0 ||
                   strcmp(argv[i], "--follow") == 0 || strcmp(argv[i], "--headers") == 0 ||
                   strcmp(argv[i], "--concurrency") == 0 || strcmp(argv[i], "--period") == 0) {
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                i++;
            }
        } else {
            fprintf(stderr, "netprobe: unknown %s option: %s\n", command, argv[i]);
            rc = -EINVAL;
        }
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(buf, "}");
    if (rc != 0) {
        lt_buf_free(buf);
        return rc;
    }
    *out_options = buf;
    return 0;
}

static int np_print_result(const lt_probe_result_t *result, bool json_mode)
{
    lt_buf_t *buf = NULL;
    int rc;

    if (result == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_new(65536u, &buf);
    if (rc != 0) {
        return rc;
    }
    rc = lt_probe_result_json(result, buf);
    if (rc != 0) {
        lt_buf_free(buf);
        return rc;
    }
    if (json_mode) {
        printf("%s\n", lt_buf_data(buf));
    } else {
        printf("%s %s -> %s\n", result->type, result->target, result->status);
        if (result->error_code != 0) {
            printf("error: %s (%d)\n", result->error_message, result->error_code);
        }
        printf("%s\n", result->result_json);
    }
    lt_buf_free(buf);
    return 0;
}

static int np_run_cli_probe(int argc, char **argv)
{
    const char *command = argv[1];
    const char *target;
    const char *type = command;
    np_core_t core;
    lt_probe_result_t result;
    lt_buf_t *options = NULL;
    bool json_mode = false;
    int rc;

    if (argc < 3) {
        return -EINVAL;
    }
    target = argv[2];
    if (strcmp(command, "https") == 0) {
        type = "http";
    }
    rc = np_cli_build_options(argc, argv, 3, command, &json_mode, &options);
    if (rc != 0) {
        return rc;
    }
    rc = np_core_init(&core, NULL);
    if (rc == 0) {
        rc = np_core_run_probe(&core, type, target, lt_buf_data(options), &result);
    }
    if (rc == 0) {
        rc = np_print_result(&result, json_mode);
    }
    np_core_free(&core);
    lt_buf_free(options);
    return rc;
}

static int np_write_all(int fd, const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t off = 0u;

    while (off < len) {
        ssize_t n = write(fd, p + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (n == 0) {
            return -EPIPE;
        }
        off += (size_t)n;
    }
    return 0;
}

static int np_perf_server(int argc, char **argv)
{
    char host[64] = "0.0.0.0";
    uint16_t port = 8099u;
    int listen_fd = -1;
    int i;
    int rc;

    for (i = 3; i < argc; i++) {
        const char *value;
        if ((value = np_arg_value(argc, argv, &i, "--bind")) != NULL) {
            np_copy(host, sizeof(host), value);
        } else if ((value = np_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (np_parse_u16(value, &port) != 0) {
                return -EINVAL;
            }
        }
    }
    rc = lt_tcp_listen(host, port, 16, &listen_fd);
    if (rc != 0) {
        return rc;
    }
    printf("netprobe perf server listening on %s:%u\n", host, (unsigned)port);
    for (;;) {
        int fd = -1;
        char peer[128] = "";
        uint16_t peer_port = 0u;
        uint64_t bytes = 0u;
        int64_t start;
        int64_t finish;

        rc = lt_tcp_accept(listen_fd, peer, sizeof(peer), &peer_port, &fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            usleep(10000);
            continue;
        }
        if (rc != 0) {
            close(listen_fd);
            return rc;
        }
        start = lt_time_monotonic_ms();
        for (;;) {
            char buf[16384];
            ssize_t n = read(fd, buf, sizeof(buf));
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
            if (n == 0) {
                break;
            }
            bytes += (uint64_t)n;
        }
        finish = lt_time_monotonic_ms();
        printf("client %s:%u bytes=%llu duration_ms=%lld mbps=%.2f\n",
               peer, (unsigned)peer_port, (unsigned long long)bytes,
               (long long)(finish - start),
               finish > start ? ((double)bytes * 8.0 / 1000000.0) /
               ((double)(finish - start) / 1000.0) : 0.0);
        close(fd);
    }
}

static int np_perf_client(int argc, char **argv)
{
    const char *host;
    uint16_t port = 8099u;
    uint32_t duration = 10u;
    bool json_mode = false;
    int fd = -1;
    int i;
    int rc;
    int64_t start;
    int64_t end;
    uint64_t bytes = 0u;
    char payload[16384];

    if (argc < 4) {
        return -EINVAL;
    }
    host = argv[3];
    for (i = 4; i < argc; i++) {
        const char *value;
        if ((value = np_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (np_parse_u16(value, &port) != 0) {
                return -EINVAL;
            }
        } else if ((value = np_arg_value(argc, argv, &i, "--duration")) != NULL) {
            duration = (uint32_t)strtoul(value, NULL, 10);
            if (duration == 0u || duration > 3600u) {
                return -EINVAL;
            }
        } else if (strcmp(argv[i], "--json") == 0) {
            json_mode = true;
        }
    }
    memset(payload, 0x5a, sizeof(payload));
    rc = lt_tcp_connect(host, port, false, &fd);
    if (rc != 0) {
        return rc;
    }
    start = lt_time_monotonic_ms();
    end = start + (int64_t)duration * 1000;
    while (lt_time_monotonic_ms() < end) {
        rc = np_write_all(fd, payload, sizeof(payload));
        if (rc != 0) {
            close(fd);
            return rc;
        }
        bytes += sizeof(payload);
    }
    close(fd);
    {
        int64_t elapsed = lt_time_monotonic_ms() - start;
        double mbps = elapsed > 0 ? ((double)bytes * 8.0 / 1000000.0) / ((double)elapsed / 1000.0) : 0.0;
        if (json_mode) {
            printf("{\"host\":\"%s\",\"port\":%u,\"bytes\":%llu,\"duration_ms\":%lld,\"mbps\":%.2f}\n",
                   host, (unsigned)port, (unsigned long long)bytes, (long long)elapsed, mbps);
        } else {
            printf("sent %llu bytes in %lld ms: %.2f Mbps\n",
                   (unsigned long long)bytes, (long long)elapsed, mbps);
        }
    }
    return 0;
}

static void np_client_refresh(np_client_t *client)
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

static void np_client_destroy(np_client_t *client)
{
    np_client_t **cursor;
    np_server_t *server;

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

static int np_send_error(np_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static int np_send_json(np_client_t *client, int status, lt_buf_t *json)
{
    int rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8",
                                          (uint64_t)lt_buf_size(json), "Cache-Control: no-store\r\n");

    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static bool np_request_authorized(np_client_t *client, const lt_http_request_t *request)
{
    char token[128];
    const char *header;

    if (!client->server->token_enabled) {
        return true;
    }
    header = lt_http_get_header(request, "X-Netprobe-Token");
    if (header != NULL && strcmp(header, client->server->token) == 0) {
        return true;
    }
    if (lt_http_query_get(request->query, "token", token, sizeof(token)) == 0 &&
        strcmp(token, client->server->token) == 0) {
        return true;
    }
    return false;
}

static int np_read_file_all(const char *path, lt_buf_t *out)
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

static int np_send_static(np_client_t *client, const lt_http_request_t *request)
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
        lt_path_join_under_root(NP_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return np_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(8192u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = np_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return np_send_error(client, 404, "file not found");
    }
    rc = lt_http_append_response_head(client->out, 200, lt_path_mime_type(path),
                                      (uint64_t)lt_buf_size(body), "Cache-Control: no-store\r\n");
    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    lt_buf_free(body);
    return rc;
}

static int np_send_builder_json(np_client_t *client, int (*builder)(lt_buf_t *))
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(65536u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = builder(json);
    if (rc == 0) {
        rc = np_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int np_send_health(np_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(4096u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = np_core_health_json(&client->server->core, json);
    if (rc == 0) {
        rc = np_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int np_send_history(np_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(65536u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = np_core_history_json(&client->server->core, json);
    if (rc == 0) {
        rc = np_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int np_send_probe_by_id(np_client_t *client, const char *id)
{
    const lt_probe_result_t *result = np_core_find_result(&client->server->core, id);
    lt_buf_t *json = NULL;
    int rc;

    if (result == NULL) {
        return np_send_error(client, 404, "probe not found");
    }
    rc = lt_buf_new(65536u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_probe_result_json(result, json);
    if (rc == 0) {
        rc = np_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int np_extract_options_object(const char *body, char *out, size_t out_size)
{
    const char *key;
    const char *p;
    int depth = 0;
    bool in_string = false;
    bool escape = false;
    size_t len;

    if (body == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    key = strstr(body, "\"options\"");
    if (key == NULL) {
        if (strlen(body) >= out_size) {
            return -ENOSPC;
        }
        strcpy(out, body);
        return 0;
    }
    p = strchr(key, ':');
    if (p == NULL) {
        return -EINVAL;
    }
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    if (*p != '{') {
        if (strlen(body) >= out_size) {
            return -ENOSPC;
        }
        strcpy(out, body);
        return 0;
    }
    key = p;
    for (; *p != '\0'; p++) {
        char c = *p;
        if (escape) {
            escape = false;
            continue;
        }
        if (in_string) {
            if (c == '\\') {
                escape = true;
            } else if (c == '"') {
                in_string = false;
            }
            continue;
        }
        if (c == '"') {
            in_string = true;
        } else if (c == '{') {
            depth++;
        } else if (c == '}') {
            depth--;
            if (depth == 0) {
                p++;
                len = (size_t)(p - key);
                if (len >= out_size) {
                    return -ENOSPC;
                }
                memcpy(out, key, len);
                out[len] = '\0';
                return 0;
            }
        }
    }
    return -EINVAL;
}

static int np_run_http_probe(np_client_t *client, const char *body)
{
    char type[64];
    char target[512];
    char options[4096];
    lt_probe_result_t result;
    lt_buf_t *json = NULL;
    int rc;

    if (body == NULL ||
        lt_json_get_string(body, "type", type, sizeof(type)) != 0 ||
        lt_json_get_string(body, "target", target, sizeof(target)) != 0) {
        return np_send_error(client, 400, "body must contain type and target");
    }
    rc = np_extract_options_object(body, options, sizeof(options));
    if (rc != 0) {
        return np_send_error(client, 400, "bad options");
    }
    rc = np_core_run_probe(&client->server->core, type, target, options, &result);
    if (rc != 0) {
        return np_send_error(client, 500, lt_strerror(rc));
    }
    rc = lt_buf_new(65536u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_probe_result_json(&result, json);
    if (rc == 0) {
        rc = np_send_json(client, 201, json);
    }
    lt_buf_free(json);
    return rc;
}

static int np_upgrade_ws(np_client_t *client, const lt_http_request_t *request)
{
    const char *key = lt_http_get_header(request, "Sec-WebSocket-Key");

    if (!np_request_authorized(client, request)) {
        return np_send_error(client, 403, "forbidden");
    }
    if (key == NULL) {
        return np_send_error(client, 400, "missing websocket key");
    }
    client->websocket = true;
    client->close_after_write = false;
    return lt_ws_append_handshake_response(client->out, key);
}

static int np_handle_request(np_client_t *client, const lt_http_request_t *request,
                             const char *body)
{
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return np_send_health(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/capabilities") == 0) {
        return np_send_builder_json(client, np_core_capabilities_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/presets") == 0) {
        return np_send_builder_json(client, np_core_presets_json);
    }
    if (strncmp(request->path, "/api/", 5u) == 0 && !np_request_authorized(client, request)) {
        return np_send_error(client, 403, "forbidden");
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/probes") == 0) {
        return np_send_history(client);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/probes") == 0) {
        return np_run_http_probe(client, body);
    }
    if (strcmp(request->method, "GET") == 0 && strncmp(request->path, "/api/probes/", 12u) == 0) {
        return np_send_probe_by_id(client, request->path + 12u);
    }
    if (strcmp(request->method, "POST") == 0 && strncmp(request->path, "/api/probes/", 12u) == 0 &&
        strstr(request->path + 12u, "/cancel") != NULL) {
        return np_send_error(client, 409, "synchronous probes cannot be cancelled after completion");
    }
    if (strcmp(request->method, "POST") == 0 &&
        (strcmp(request->path, "/api/perf/server/start") == 0 ||
         strcmp(request->path, "/api/perf/server/stop") == 0)) {
        return np_send_error(client, 501, "perf server is available through CLI in v1");
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/ws/probes") == 0) {
        return np_upgrade_ws(client, request);
    }
    if (strcmp(request->method, "GET") == 0) {
        return np_send_static(client, request);
    }
    return np_send_error(client, 405, "method not allowed");
}

static void np_ws_send_event_probe(np_client_t *client, const char *event, const lt_probe_result_t *result)
{
    lt_buf_t *json = NULL;
    int rc;

    if (lt_buf_size(client->out) > NP_OUT_LIMIT / 2u || lt_buf_new(65536u, &json) != 0) {
        return;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "event", event, false);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"probe\":");
    rc = rc != 0 ? rc : lt_probe_result_json(result, json);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        (void)lt_ws_append_text(client->out, lt_buf_data(json));
    }
    lt_buf_free(json);
}

static void np_ws_send_simple(np_client_t *client, const char *event, const char *message)
{
    lt_buf_t *json = NULL;

    if (lt_buf_new(512u, &json) != 0) {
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

static void np_handle_ws_text(np_client_t *client, const char *text)
{
    char event[64] = "";

    if (lt_json_get_string(text, "event", event, sizeof(event)) != 0) {
        return;
    }
    if (strcmp(event, "ping") == 0) {
        np_ws_send_simple(client, "pong", "");
    } else if (strcmp(event, "subscribe") == 0 || strcmp(event, "hello") == 0) {
        np_ws_send_simple(client, "probe_progress", "subscribed");
    } else if (strcmp(event, "cancel_probe") == 0) {
        np_ws_send_simple(client, "probe_cancelled", "synchronous probe already completed or not running");
    } else if (strcmp(event, "start_probe") == 0) {
        char type[64];
        char target[512];
        char options[4096];
        lt_probe_result_t result;
        int rc;

        if (lt_json_get_string(text, "type", type, sizeof(type)) != 0 ||
            lt_json_get_string(text, "target", target, sizeof(target)) != 0) {
            np_ws_send_simple(client, "probe_error", "missing type or target");
            return;
        }
        if (np_extract_options_object(text, options, sizeof(options)) != 0) {
            np_copy(options, sizeof(options), text);
        }
        rc = np_core_run_probe(&client->server->core, type, target, options, &result);
        if (rc != 0) {
            np_ws_send_simple(client, "probe_error", lt_strerror(rc));
            return;
        }
        np_ws_send_event_probe(client, "probe_started", &result);
        np_ws_send_event_probe(client, "probe_result", &result);
    } else {
        np_ws_send_simple(client, "probe_error", "unknown event");
    }
    np_client_refresh(client);
}

static int np_process_ws(np_client_t *client)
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
                np_handle_ws_text(client, payload);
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

static int np_process_http(np_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    char *body = NULL;
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in), &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return np_send_error(client, 400, "bad request");
    }
    if (request.body_length > 0u) {
        body = (char *)calloc(1u, request.body_length + 1u);
        if (body == NULL) {
            return -ENOMEM;
        }
        memcpy(body, lt_buf_data(client->in) + request.body_offset, request.body_length);
    }
    rc = np_handle_request(client, &request, body == NULL ? "" : body);
    free(body);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static void np_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    np_client_t *client = (np_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        np_client_destroy(client);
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
                np_client_destroy(client);
                return;
            }
            if (n == 0) {
                np_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > NP_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                np_client_destroy(client);
                return;
            }
        }
        if (client->websocket) {
            if (np_process_ws(client) != 0) {
                np_client_destroy(client);
                return;
            }
        } else if (np_process_http(client) != 0) {
            np_client_destroy(client);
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
                np_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && client->close_after_write) {
            np_client_destroy(client);
            return;
        }
    }
    if (lt_buf_size(client->out) > NP_OUT_LIMIT) {
        np_client_destroy(client);
        return;
    }
    np_client_refresh(client);
}

static void np_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    np_server_t *server = (np_server_t *)user_data;

    (void)loop;
    (void)watch;
    (void)events;
    for (;;) {
        np_client_t *client;
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        if (server->client_count >= NP_MAX_CLIENTS) {
            close(client_fd);
            continue;
        }
        client = (np_client_t *)calloc(1u, sizeof(*client));
        if (client == NULL) {
            close(client_fd);
            continue;
        }
        client->server = server;
        client->fd = client_fd;
        if (lt_buf_new(4096u, &client->in) != 0 ||
            lt_buf_new(4096u, &client->out) != 0 ||
            lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, np_client_cb, client, &client->watch) != 0) {
            np_client_destroy(client);
            continue;
        }
        client->next = server->clients;
        server->clients = client;
        server->client_count++;
    }
}

static int np_server_start(np_server_t *server)
{
    int rc;

    rc = lt_loop_new(&server->loop);
    if (rc != 0) {
        return rc;
    }
    rc = lt_tcp_listen(server->host, server->port, 128, &server->listen_fd);
    if (rc != 0) {
        lt_log_error("netprobe listen failed on %s:%u: %s", server->host, (unsigned)server->port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->listen_fd, LT_FD_READABLE, np_accept_cb, server, &server->listen_watch);
    if (rc != 0) {
        return rc;
    }
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    lt_log_info("netprobe listening on http://%s:%u", server->host, (unsigned)server->port);
    if (server->token_enabled) {
        lt_log_info("netprobe token authentication is enabled");
    }
    return lt_loop_run(server->loop);
}

static void np_server_cleanup(np_server_t *server)
{
    while (server->clients != NULL) {
        np_client_destroy(server->clients);
    }
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->listen_watch);
    if (server->listen_fd >= 0) {
        close(server->listen_fd);
    }
    lt_loop_free(server->loop);
    np_core_free(&server->core);
}

static int np_run_serve(int argc, char **argv)
{
    np_server_t server;
    int i;
    int rc;

    memset(&server, 0, sizeof(server));
    server.listen_fd = -1;
    np_copy(server.host, sizeof(server.host), "127.0.0.1");
    server.port = 8089u;
    rc = np_core_init(&server.core, NULL);
    if (rc != 0) {
        return rc;
    }
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = np_arg_value(argc, argv, &i, "--bind")) != NULL) {
            np_copy(server.host, sizeof(server.host), value);
        } else if ((value = np_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (np_parse_u16(value, &server.port) != 0) {
                np_core_free(&server.core);
                return -EINVAL;
            }
        } else if ((value = np_arg_value(argc, argv, &i, "--token")) != NULL) {
            if (strcmp(value, "off") == 0) {
                server.token_enabled = false;
                server.token[0] = '\0';
            } else if (strcmp(value, "auto") == 0) {
                server.token_enabled = true;
                if (lt_random_hex(server.token, sizeof(server.token), 16u) != 0) {
                    np_core_free(&server.core);
                    return -EIO;
                }
                printf("netprobe admin token: %s\n", server.token);
            } else {
                server.token_enabled = true;
                np_copy(server.token, sizeof(server.token), value);
            }
        } else if (strcmp(argv[i], "--help") == 0) {
            np_usage(stdout, argv[0]);
            np_core_free(&server.core);
            return 0;
        } else {
            np_usage(stderr, argv[0]);
            np_core_free(&server.core);
            return -EINVAL;
        }
    }
    rc = np_server_start(&server);
    np_server_cleanup(&server);
    return rc;
}

int main(int argc, char **argv)
{
    int rc;

    if (argc < 2 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "help") == 0) {
        np_usage(argc >= 2 ? stdout : stderr, argv[0]);
        return argc >= 2 ? 0 : 1;
    }
    if (strcmp(argv[1], "serve") == 0) {
        rc = np_run_serve(argc, argv);
    } else if (strcmp(argv[1], "perf") == 0 && argc >= 3 && strcmp(argv[2], "server") == 0) {
        rc = np_perf_server(argc, argv);
    } else if (strcmp(argv[1], "perf") == 0 && argc >= 3 && strcmp(argv[2], "client") == 0) {
        rc = np_perf_client(argc, argv);
    } else if (strcmp(argv[1], "ping") == 0 || strcmp(argv[1], "trace") == 0 ||
               strcmp(argv[1], "mtr") == 0 || strcmp(argv[1], "dns") == 0 ||
               strcmp(argv[1], "tcp") == 0 || strcmp(argv[1], "udp") == 0 ||
               strcmp(argv[1], "http") == 0 || strcmp(argv[1], "https") == 0 ||
               strcmp(argv[1], "tls") == 0 || strcmp(argv[1], "discover") == 0 ||
               strcmp(argv[1], "scan") == 0 || strcmp(argv[1], "pmtu") == 0 ||
               strcmp(argv[1], "rdns") == 0 || strcmp(argv[1], "whois") == 0) {
        rc = np_run_cli_probe(argc, argv);
    } else {
        np_usage(stderr, argv[0]);
        rc = -EINVAL;
    }
    if (rc != 0) {
        fprintf(stderr, "netprobe: %s\n", lt_strerror(rc));
    }
    return rc == 0 ? 0 : 1;
}
