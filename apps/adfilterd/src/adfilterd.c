#include "af_core.h"

#include <tools/tools.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef AF_WEB_ROOT
#define AF_WEB_ROOT "apps/adfilterd/web"
#endif

#define AF_HTTP_READ_LIMIT (512u * 1024u)
#define AF_HTTP_OUT_LIMIT (2u * 1024u * 1024u)
#define AF_MAX_WS_CLIENTS 128
#define AF_DNS_TCP_LIMIT 128

typedef struct af_client af_client_t;

typedef struct af_server {
    lt_loop_t *loop;
    af_core_t core;
    lt_cache_t *cache;
    int http_fd;
    int udp_fd;
    int tcp_fd;
    lt_fd_t *http_watch;
    lt_fd_t *udp_watch;
    lt_fd_t *tcp_watch;
    lt_signal_t *sigint_watch;
    lt_signal_t *sigterm_watch;
    lt_timer_t *tick_timer;
    af_client_t *clients;
    size_t client_count;
    char web_host[64];
    uint16_t web_port;
    char dns_host[64];
    uint16_t dns_port;
    char token[65];
    bool token_enabled;
} af_server_t;

struct af_client {
    af_server_t *server;
    int fd;
    lt_fd_t *watch;
    lt_buf_t *in;
    lt_buf_t *out;
    bool websocket;
    bool dns_tcp;
    bool close_after_write;
    af_client_t *next;
};

static void af_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst != NULL && dst_size > 0u) {
        (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
    }
}

static const char *af_arg_value(int argc, char **argv, int *index, const char *name)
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

static int af_parse_u16(const char *text, uint16_t *out)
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

static void af_usage(FILE *out, const char *program)
{
    fprintf(out,
            "Usage:\n"
            "  %s serve [--config PATH] [--mode dev|gateway] [--web-bind HOST] [--web-port N] [--dns-bind HOST] [--dns-port N] [--upstream DNS] [--token off|auto|TOKEN] [--rule RULE] [--list URL]\n"
            "  %s test DOMAIN [--rule RULE] [--list URL] [--upstream DNS]\n"
            "  %s update-lists --list URL [--output PATH]\n"
            "  %s nft install|remove|status [--lan-if IFACE] [--dns-port N] [--redirect-port N] [--block-dot]\n",
            program, program, program, program);
}

static int af_udp_bind(const char *host, uint16_t port, int *out_fd)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *it;
    char service[16];
    int rc;

    if (host == NULL || out_fd == NULL) {
        return -EINVAL;
    }
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_family = AF_UNSPEC;
    hints.ai_flags = AI_PASSIVE;
    (void)snprintf(service, sizeof(service), "%u", (unsigned)port);
    rc = getaddrinfo(host[0] == '\0' ? NULL : host, service, &hints, &res);
    if (rc != 0) {
        return -EADDRNOTAVAIL;
    }
    for (it = res; it != NULL; it = it->ai_next) {
        int fd = socket(it->ai_family, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, it->ai_protocol);
        int yes = 1;
        if (fd < 0) {
            continue;
        }
        (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        if (bind(fd, it->ai_addr, it->ai_addrlen) == 0) {
            *out_fd = fd;
            freeaddrinfo(res);
            return 0;
        }
        rc = -errno;
        close(fd);
    }
    freeaddrinfo(res);
    return rc == 0 ? -EADDRNOTAVAIL : rc;
}

static int af_read_file_all(const char *path, lt_buf_t *out)
{
    int fd;
    char chunk[8192];

    if (path == NULL || out == NULL) {
        return -EINVAL;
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

static int af_load_rules_file(af_core_t *core, const char *path)
{
    lt_buf_t *buf = NULL;
    int rc = lt_buf_new(8192u, &buf);

    if (rc != 0) {
        return rc;
    }
    rc = af_read_file_all(path, buf);
    if (rc == 0) {
        rc = af_core_add_rules_buffer(core, lt_buf_data(buf), path);
    }
    lt_buf_free(buf);
    return rc;
}

static int af_update_lists(af_core_t *core)
{
    size_t i;
    lt_filter_stats_t before;
    int last_rc = 0;

    if (core == NULL) {
        return -EINVAL;
    }
    for (i = 0u; i < core->list_count; i++) {
        af_list_t *list = &core->lists[i];
        lt_buf_t *body = NULL;
        lt_http_client_result_t result;
        int rc;

        if (!list->enabled) {
            af_copy(list->status, sizeof(list->status), "disabled");
            continue;
        }
        lt_filter_stats(core->filter, &before);
        list->rules_before = before.rules;
        rc = lt_buf_new(65536u, &body);
        if (rc != 0) {
            last_rc = rc;
            continue;
        }
        rc = lt_http_client_fetch(list->url, 10000u, 8u * 1024u * 1024u, body, &result);
        if (rc == 0) {
            rc = af_core_add_rules_buffer(core, lt_buf_data(body), list->name);
        }
        if (rc == 0) {
            lt_filter_stats_t after;
            lt_filter_stats(core->filter, &after);
            list->rules_after = after.rules;
            list->updated_ms = lt_time_wall_ms();
            af_copy(list->status, sizeof(list->status), "ok");
        } else {
            af_copy(list->status, sizeof(list->status), lt_strerror(rc));
            last_rc = rc;
        }
        lt_buf_free(body);
    }
    return last_rc;
}

static int af_apply_config(af_server_t *server, const char *path)
{
    lt_config_t *config = NULL;
    const char *text;
    int value;
    bool flag;
    int rc;

    if (path == NULL || path[0] == '\0') {
        return 0;
    }
    rc = lt_config_load(path, &config);
    if (rc != 0) {
        return rc;
    }
    if (lt_config_get_string(config, "server", "web_bind", &text) == 0 ||
        lt_config_get_string(config, "server", "bind", &text) == 0) {
        af_copy(server->web_host, sizeof(server->web_host), text);
    }
    if (lt_config_get_int(config, "server", "web_port", &value) == 0 && value > 0 && value <= 65535) {
        server->web_port = (uint16_t)value;
    }
    if (lt_config_get_string(config, "dns", "bind", &text) == 0) {
        af_copy(server->dns_host, sizeof(server->dns_host), text);
    }
    if (lt_config_get_int(config, "dns", "port", &value) == 0 && value > 0 && value <= 65535) {
        server->dns_port = (uint16_t)value;
    }
    if (lt_config_get_string(config, "dns", "upstream", &text) == 0) {
        af_copy(server->core.config.upstream, sizeof(server->core.config.upstream), text);
    }
    if (lt_config_get_string(config, "dns", "block_mode", &text) == 0) {
        if (strcmp(text, "nxdomain") == 0) {
            server->core.config.block_mode = AF_BLOCK_NXDOMAIN;
        } else if (strcmp(text, "refused") == 0) {
            server->core.config.block_mode = AF_BLOCK_REFUSED;
        } else {
            server->core.config.block_mode = AF_BLOCK_NULL_IP;
        }
    }
    if (lt_config_get_string(config, "rules", "file", &text) == 0) {
        (void)af_load_rules_file(&server->core, text);
    }
    if (lt_config_get_string(config, "lists", "url", &text) == 0) {
        (void)af_core_add_list(&server->core, "default", text, true);
    }
    if (lt_config_get_bool(config, "lists", "update_on_start", &flag) == 0 && flag) {
        (void)af_update_lists(&server->core);
    }
    if (lt_config_get_string(config, "server", "token", &text) == 0 && strcmp(text, "off") != 0) {
        server->token_enabled = true;
        af_copy(server->token, sizeof(server->token), text);
    }
    lt_config_free(config);
    return 0;
}

static int af_dns_handle_query(af_server_t *server, const unsigned char *query, size_t query_len,
                               const char *client, unsigned char *response,
                               size_t response_size, size_t *response_len)
{
    lt_dns_question_t question;
    af_match_t match;
    af_decision_t decision;
    int64_t start = lt_time_monotonic_ms();
    char cache_key[384];
    int rc;

    rc = lt_dns_parse_question(query, query_len, &question);
    if (rc != 0) {
        return lt_dns_build_response(query, query_len, 1, NULL, NULL, 0u,
                                     response, response_size, response_len);
    }
    decision = af_core_match(&server->core, question.name, &match);
    if (decision == AF_DECISION_ALLOW) {
        decision = AF_DECISION_FORWARD;
    }
    if (decision == AF_DECISION_BLOCK) {
        int rcode = 0;
        const char *addr4 = server->core.config.null_ipv4;
        const char *addr6 = server->core.config.null_ipv6;
        if (server->core.config.block_mode == AF_BLOCK_NXDOMAIN) {
            rcode = 3;
            addr4 = NULL;
            addr6 = NULL;
        } else if (server->core.config.block_mode == AF_BLOCK_REFUSED) {
            rcode = 5;
            addr4 = NULL;
            addr6 = NULL;
        }
        rc = lt_dns_build_response(query, query_len, rcode, addr4, addr6,
                                   server->core.config.block_ttl,
                                   response, response_size, response_len);
        af_core_log_query(&server->core, client, question.name, question.type,
                          AF_DECISION_BLOCK, match.rule, match.source, rcode,
                          (int)(lt_time_monotonic_ms() - start));
        return rc;
    }
    (void)snprintf(cache_key, sizeof(cache_key), "%s:%u", question.name, (unsigned)question.type);
    rc = lt_cache_get(server->cache, cache_key, response, response_size, response_len, lt_time_wall_ms());
    if (rc == 0) {
        response[0] = query[0];
        response[1] = query[1];
        af_core_log_query(&server->core, client, question.name, question.type,
                          AF_DECISION_CACHE, "", "", 0, (int)(lt_time_monotonic_ms() - start));
        return 0;
    }
    rc = lt_dns_exchange(server->core.config.upstream[0] == '\0' ? NULL : server->core.config.upstream,
                         query, query_len, 3000u, false, response, response_size, response_len);
    if (rc == 0) {
        (void)lt_cache_put(server->cache, cache_key, response, *response_len, 30000,
                           lt_time_wall_ms());
        af_core_log_query(&server->core, client, question.name, question.type,
                          AF_DECISION_FORWARD, "", "", 0, (int)(lt_time_monotonic_ms() - start));
        return 0;
    }
    rc = lt_dns_build_response(query, query_len, 2, NULL, NULL, 0u,
                               response, response_size, response_len);
    af_core_log_query(&server->core, client, question.name, question.type,
                      AF_DECISION_ERROR, "", "", 2, (int)(lt_time_monotonic_ms() - start));
    return rc;
}

static void af_udp_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    af_server_t *server = (af_server_t *)user_data;
    (void)loop;
    (void)watch;
    (void)events;

    for (;;) {
        unsigned char query[LT_DNS_MAX_MESSAGE];
        unsigned char response[LT_DNS_MAX_MESSAGE];
        struct sockaddr_storage addr;
        socklen_t addr_len = sizeof(addr);
        char host[NI_MAXHOST] = "";
        size_t response_len = 0u;
        ssize_t n = recvfrom(fd, query, sizeof(query), 0, (struct sockaddr *)&addr, &addr_len);

        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                break;
            }
            break;
        }
        (void)getnameinfo((struct sockaddr *)&addr, addr_len, host, sizeof(host), NULL, 0,
                          NI_NUMERICHOST);
        if (af_dns_handle_query(server, query, (size_t)n, host, response, sizeof(response),
                                &response_len) == 0) {
            (void)sendto(fd, response, response_len, 0, (struct sockaddr *)&addr, addr_len);
        }
    }
}

static void af_client_refresh(af_client_t *client)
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

static void af_client_destroy(af_client_t *client)
{
    af_client_t **cursor;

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

static int af_send_error(af_client_t *client, int status, const char *message)
{
    client->close_after_write = true;
    return lt_http_append_error(client->out, status, message);
}

static int af_send_json(af_client_t *client, int status, lt_buf_t *json)
{
    int rc = lt_http_append_response_head(client->out, status, "application/json; charset=utf-8",
                                          (uint64_t)lt_buf_size(json), "Cache-Control: no-store\r\n");

    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(json), lt_buf_size(json));
    client->close_after_write = true;
    return rc;
}

static bool af_request_authorized(af_client_t *client, const lt_http_request_t *request)
{
    char token[128];
    const char *header;

    if (!client->server->token_enabled) {
        return true;
    }
    header = lt_http_get_header(request, "X-Adfilterd-Token");
    if (header != NULL && strcmp(header, client->server->token) == 0) {
        return true;
    }
    return lt_http_query_get(request->query, "token", token, sizeof(token)) == 0 &&
           strcmp(token, client->server->token) == 0;
}

static int af_send_static(af_client_t *client, const lt_http_request_t *request)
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
        lt_path_join_under_root(AF_WEB_ROOT, relative, path, sizeof(path)) != 0) {
        return af_send_error(client, 403, "invalid path");
    }
    rc = lt_buf_new(8192u, &body);
    if (rc != 0) {
        return rc;
    }
    rc = af_read_file_all(path, body);
    if (rc != 0) {
        lt_buf_free(body);
        return af_send_error(client, 404, "file not found");
    }
    rc = lt_http_append_response_head(client->out, 200, lt_path_mime_type(path),
                                      (uint64_t)lt_buf_size(body), "Cache-Control: no-store\r\n");
    rc = rc != 0 ? rc : lt_buf_append(client->out, lt_buf_data(body), lt_buf_size(body));
    client->close_after_write = true;
    lt_buf_free(body);
    return rc;
}

static int af_send_core_json(af_client_t *client, int (*builder)(const af_core_t *, lt_buf_t *))
{
    lt_buf_t *json = NULL;
    int rc = lt_buf_new(262144u, &json);

    if (rc != 0) {
        return rc;
    }
    rc = builder(&client->server->core, json);
    if (rc == 0) {
        rc = af_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int af_send_query_log(af_client_t *client, const lt_http_request_t *request)
{
    char text[32];
    size_t limit = 100u;
    lt_buf_t *json = NULL;
    int rc;

    if (lt_http_query_get(request->query, "limit", text, sizeof(text)) == 0) {
        limit = (size_t)strtoul(text, NULL, 10);
    }
    rc = lt_buf_new(262144u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = af_core_query_log_json(&client->server->core, limit, json);
    if (rc == 0) {
        rc = af_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int af_send_test(af_client_t *client, const char *body)
{
    char domain[256] = "";
    af_match_t match;
    af_decision_t decision;
    lt_buf_t *json = NULL;
    int rc;

    if (lt_json_get_string(body, "domain", domain, sizeof(domain)) != 0 &&
        lt_json_get_string(body, "q", domain, sizeof(domain)) != 0) {
        return af_send_error(client, 400, "missing domain");
    }
    decision = af_core_match(&client->server->core, domain, &match);
    rc = lt_buf_new(2048u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "domain", domain, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "normalized", match.normalized, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "decision", af_decision_name(decision), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "rule", match.rule, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "source", match.source, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = af_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int af_handle_rule_post(af_client_t *client, const char *body)
{
    char rule[512] = "";
    char source[128] = "api";
    lt_buf_t *json = NULL;
    int rc;

    if (lt_json_get_string(body, "rule", rule, sizeof(rule)) != 0) {
        return af_send_error(client, 400, "missing rule");
    }
    (void)lt_json_get_string(body, "source", source, sizeof(source));
    rc = af_core_add_rule(&client->server->core, rule, source);
    if (rc != 0) {
        return af_send_error(client, 400, lt_strerror(rc));
    }
    rc = lt_buf_new(256u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{\"ok\":true}");
    if (rc == 0) {
        rc = af_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int af_handle_list_post(af_client_t *client, const char *body)
{
    char name[64] = "list";
    char url[512] = "";
    bool enabled = true;
    lt_buf_t *json = NULL;
    int rc;

    if (lt_json_get_string(body, "url", url, sizeof(url)) != 0) {
        return af_send_error(client, 400, "missing url");
    }
    (void)lt_json_get_string(body, "name", name, sizeof(name));
    (void)lt_json_get_bool(body, "enabled", &enabled);
    rc = af_core_add_list(&client->server->core, name, url, enabled);
    if (rc != 0) {
        return af_send_error(client, 400, lt_strerror(rc));
    }
    rc = lt_buf_new(256u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{\"ok\":true}");
    if (rc == 0) {
        rc = af_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int af_send_cache_flush(af_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc;

    lt_cache_clear(client->server->cache);
    rc = lt_buf_new(256u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{\"ok\":true}");
    if (rc == 0) {
        rc = af_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int af_send_router_status(af_client_t *client)
{
    char command[LT_NFT_COMMAND_LEN];
    lt_nft_dns_redirect_options_t options;
    lt_buf_t *json = NULL;
    int rc;

    lt_nft_dns_redirect_options_defaults(&options);
    rc = lt_nft_dns_redirect_build_command(LT_NFT_ACTION_STATUS, &options, command, sizeof(command));
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_new(2048u, &json);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "table", "inet adfilterd", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "status_command", command, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        rc = af_send_json(client, 200, json);
    }
    lt_buf_free(json);
    return rc;
}

static int af_http_router_action(af_client_t *client, lt_nft_action_t action)
{
    lt_nft_dns_redirect_options_t options;
    char command[LT_NFT_COMMAND_LEN] = "";
    lt_buf_t *json = NULL;
    int rc;
    int action_rc;

    lt_nft_dns_redirect_options_defaults(&options);
    options.redirect_port = client->server->dns_port;
    action_rc = lt_nft_dns_redirect_run(action, &options, command, sizeof(command));
    rc = lt_buf_new(4096u, &json);
    if (rc != 0) {
        return rc;
    }
    (void)lt_buf_append_cstr(json, "{");
    (void)lt_json_append_key_bool(json, "ok", action_rc == 0, false);
    (void)lt_json_append_key_string(json, "error", action_rc == 0 ? "" : lt_strerror(action_rc), true);
    (void)lt_json_append_key_string(json, "command", command, true);
    (void)lt_buf_append_cstr(json, "}");
    rc = af_send_json(client, action_rc == 0 ? 200 : 500, json);
    lt_buf_free(json);
    return rc;
}

static int af_upgrade_ws(af_client_t *client, const lt_http_request_t *request)
{
    const char *key = lt_http_get_header(request, "Sec-WebSocket-Key");

    if (!af_request_authorized(client, request)) {
        return af_send_error(client, 403, "forbidden");
    }
    if (key == NULL) {
        return af_send_error(client, 400, "missing websocket key");
    }
    client->websocket = true;
    client->close_after_write = false;
    return lt_ws_append_handshake_response(client->out, key);
}

static int af_handle_request(af_client_t *client, const lt_http_request_t *request, const char *body)
{
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/health") == 0) {
        return af_send_core_json(client, af_core_health_json);
    }
    if (strncmp(request->path, "/api/", 5u) == 0 && !af_request_authorized(client, request)) {
        return af_send_error(client, 403, "forbidden");
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/status") == 0) {
        return af_send_core_json(client, af_core_snapshot_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/stats") == 0) {
        return af_send_core_json(client, af_core_stats_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/query-log") == 0) {
        return af_send_query_log(client, request);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/rules") == 0) {
        return af_send_core_json(client, af_core_rules_json);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/rules") == 0) {
        return af_handle_rule_post(client, body);
    }
    if (strcmp(request->method, "DELETE") == 0 && strcmp(request->path, "/api/rules") == 0) {
        af_core_clear_rules(&client->server->core);
        return af_send_core_json(client, af_core_rules_json);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/lists") == 0) {
        return af_send_core_json(client, af_core_lists_json);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/lists") == 0) {
        return af_handle_list_post(client, body);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/lists/update") == 0) {
        (void)af_update_lists(&client->server->core);
        return af_send_core_json(client, af_core_lists_json);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/test") == 0) {
        return af_send_test(client, body);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/cache") == 0) {
        lt_buf_t *json = NULL;
        int rc = lt_buf_new(256u, &json);
        if (rc != 0) {
            return rc;
        }
        (void)lt_buf_appendf(json, "{\"entries\":%zu}", lt_cache_size(client->server->cache));
        rc = af_send_json(client, 200, json);
        lt_buf_free(json);
        return rc;
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/cache/flush") == 0) {
        return af_send_cache_flush(client);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/api/router/status") == 0) {
        return af_send_router_status(client);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/router/nft/install") == 0) {
        return af_http_router_action(client, LT_NFT_ACTION_INSTALL);
    }
    if (strcmp(request->method, "POST") == 0 && strcmp(request->path, "/api/router/nft/remove") == 0) {
        return af_http_router_action(client, LT_NFT_ACTION_REMOVE);
    }
    if (strcmp(request->method, "GET") == 0 && strcmp(request->path, "/ws/events") == 0) {
        return af_upgrade_ws(client, request);
    }
    if (strcmp(request->method, "GET") == 0) {
        return af_send_static(client, request);
    }
    return af_send_error(client, 405, "method not allowed");
}

static void af_ws_send_simple(af_client_t *client, const char *event, const char *message)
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

static void af_ws_send_snapshot(af_client_t *client)
{
    lt_buf_t *json = NULL;
    int rc;

    if (lt_buf_size(client->out) > AF_HTTP_OUT_LIMIT / 2u ||
        lt_buf_new(262144u, &json) != 0) {
        return;
    }
    rc = lt_buf_append_cstr(json, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(json, "event", "snapshot", false);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, ",\"snapshot\":");
    rc = rc != 0 ? rc : af_core_snapshot_json(&client->server->core, json);
    rc = rc != 0 ? rc : lt_buf_append_cstr(json, "}");
    if (rc == 0) {
        (void)lt_ws_append_text(client->out, lt_buf_data(json));
    }
    lt_buf_free(json);
}

static void af_broadcast_snapshot(af_server_t *server)
{
    af_client_t *client;

    for (client = server->clients; client != NULL; client = client->next) {
        if (client->websocket) {
            af_ws_send_snapshot(client);
            af_client_refresh(client);
        }
    }
}

static void af_handle_ws_text(af_client_t *client, const char *text)
{
    char event[64] = "";

    if (lt_json_get_string(text, "event", event, sizeof(event)) != 0) {
        return;
    }
    if (strcmp(event, "ping") == 0) {
        af_ws_send_simple(client, "pong", "");
    } else if (strcmp(event, "hello") == 0 || strcmp(event, "set_filter") == 0) {
        af_ws_send_snapshot(client);
    } else {
        af_ws_send_simple(client, "error", "unknown event");
    }
    af_client_refresh(client);
}

static int af_process_ws(af_client_t *client)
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
                af_handle_ws_text(client, payload);
            }
        } else if (frame.opcode == LT_WS_CLOSE) {
            (void)lt_ws_append_close(client->out, 1000u, "bye");
            client->close_after_write = true;
        } else if (frame.opcode == LT_WS_PING) {
            rc = lt_ws_unmask_payload(&frame, (const unsigned char *)lt_buf_data(client->in),
                                      payload, sizeof(payload));
            if (rc == 0) {
                (void)lt_ws_append_pong(client->out, payload, (size_t)frame.payload_len);
            }
        }
        (void)lt_buf_consume(client->in, consumed);
    }
    return 0;
}

static int af_process_http(af_client_t *client)
{
    lt_http_request_t request;
    size_t consumed = 0u;
    const char *body = "";
    int rc = lt_http_parse_request(lt_buf_data(client->in), lt_buf_size(client->in),
                                   &request, &consumed);

    if (rc == -EAGAIN) {
        return 0;
    }
    if (rc != 0) {
        return af_send_error(client, 400, "bad request");
    }
    if (request.body_length > 0u) {
        body = lt_buf_data(client->in) + request.body_offset;
    }
    rc = af_handle_request(client, &request, body);
    (void)lt_buf_consume(client->in, consumed);
    return rc;
}

static int af_process_dns_tcp(af_client_t *client)
{
    while (lt_buf_size(client->in) >= 2u) {
        const unsigned char *data = (const unsigned char *)lt_buf_data(client->in);
        uint16_t nlen = (uint16_t)(((uint16_t)data[0] << 8u) | data[1]);
        unsigned char response[LT_DNS_MAX_MESSAGE];
        size_t response_len = 0u;
        char peer[64] = "";

        if (nlen > LT_DNS_MAX_MESSAGE) {
            return -EINVAL;
        }
        if (lt_buf_size(client->in) < 2u + nlen) {
            return 0;
        }
        (void)lt_tcp_peer_name(client->fd, peer, sizeof(peer), NULL);
        if (af_dns_handle_query(client->server, data + 2u, nlen, peer,
                                response, sizeof(response), &response_len) == 0) {
            unsigned char prefix[2];
            prefix[0] = (unsigned char)(response_len >> 8u);
            prefix[1] = (unsigned char)(response_len & 0xffu);
            (void)lt_buf_append(client->out, prefix, sizeof(prefix));
            (void)lt_buf_append(client->out, response, response_len);
        }
        (void)lt_buf_consume(client->in, 2u + nlen);
    }
    return 0;
}

static void af_client_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    af_client_t *client = (af_client_t *)user_data;
    char buf[8192];

    (void)loop;
    (void)watch;
    if ((events & (LT_FD_ERROR | LT_FD_HANGUP)) != 0u) {
        af_client_destroy(client);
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
                af_client_destroy(client);
                return;
            }
            if (n == 0) {
                af_client_destroy(client);
                return;
            }
            if (lt_buf_size(client->in) + (size_t)n > AF_HTTP_READ_LIMIT ||
                lt_buf_append(client->in, buf, (size_t)n) != 0) {
                af_client_destroy(client);
                return;
            }
        }
        if (client->dns_tcp) {
            if (af_process_dns_tcp(client) != 0) {
                af_client_destroy(client);
                return;
            }
        } else if (client->websocket) {
            if (af_process_ws(client) != 0) {
                af_client_destroy(client);
                return;
            }
        } else if (af_process_http(client) != 0) {
            af_client_destroy(client);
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
                af_client_destroy(client);
                return;
            }
            if (n == 0) {
                break;
            }
            (void)lt_buf_consume(client->out, (size_t)n);
        }
        if (lt_buf_size(client->out) == 0u && client->close_after_write) {
            af_client_destroy(client);
            return;
        }
    }
    if (lt_buf_size(client->out) > AF_HTTP_OUT_LIMIT) {
        af_client_destroy(client);
        return;
    }
    af_client_refresh(client);
}

static void af_accept_client(af_server_t *server, int client_fd, bool dns_tcp)
{
    af_client_t *client;

    if (server->client_count >= AF_MAX_WS_CLIENTS) {
        close(client_fd);
        return;
    }
    client = (af_client_t *)calloc(1u, sizeof(*client));
    if (client == NULL) {
        close(client_fd);
        return;
    }
    client->server = server;
    client->fd = client_fd;
    client->dns_tcp = dns_tcp;
    if (lt_buf_new(4096u, &client->in) != 0 ||
        lt_buf_new(4096u, &client->out) != 0 ||
        lt_fd_watch(server->loop, client_fd, LT_FD_READABLE, af_client_cb, client,
                    &client->watch) != 0) {
        af_client_destroy(client);
        return;
    }
    client->next = server->clients;
    server->clients = client;
    server->client_count++;
}

static void af_accept_cb(lt_loop_t *loop, lt_fd_t *watch, int fd, uint32_t events, void *user_data)
{
    af_server_t *server = (af_server_t *)user_data;
    bool dns_tcp = fd == server->tcp_fd;

    (void)loop;
    (void)watch;
    (void)events;
    for (;;) {
        int client_fd = -1;
        int rc = lt_tcp_accept(fd, NULL, 0u, NULL, &client_fd);
        if (rc == -EAGAIN || rc == -EWOULDBLOCK) {
            break;
        }
        if (rc != 0) {
            break;
        }
        af_accept_client(server, client_fd, dns_tcp);
    }
}

static void af_tick_cb(lt_loop_t *loop, lt_timer_t *timer, void *user_data)
{
    af_server_t *server = (af_server_t *)user_data;

    (void)loop;
    (void)timer;
    (void)lt_cache_expire(server->cache, lt_time_wall_ms());
    af_broadcast_snapshot(server);
}

static int af_apply_token(af_server_t *server, const char *value)
{
    if (value == NULL || strcmp(value, "off") == 0) {
        server->token_enabled = false;
        server->token[0] = '\0';
    } else if (strcmp(value, "auto") == 0) {
        server->token_enabled = true;
        if (lt_random_hex(server->token, sizeof(server->token), 16u) != 0) {
            return -EIO;
        }
        printf("adfilterd admin token: %s\n", server->token);
    } else {
        server->token_enabled = true;
        af_copy(server->token, sizeof(server->token), value);
    }
    return 0;
}

static void af_server_defaults(af_server_t *server)
{
    memset(server, 0, sizeof(*server));
    server->http_fd = -1;
    server->udp_fd = -1;
    server->tcp_fd = -1;
    af_copy(server->web_host, sizeof(server->web_host), "127.0.0.1");
    server->web_port = 8093u;
    af_copy(server->dns_host, sizeof(server->dns_host), "127.0.0.1");
    server->dns_port = 5353u;
}

static int af_server_start(af_server_t *server)
{
    int rc;

    rc = lt_loop_new(&server->loop);
    if (rc != 0) {
        return rc;
    }
    rc = lt_cache_new(1024u, &server->cache);
    if (rc != 0) {
        return rc;
    }
    rc = af_udp_bind(server->dns_host, server->dns_port, &server->udp_fd);
    if (rc != 0) {
        lt_log_error("adfilterd DNS UDP bind failed on %s:%u: %s",
                     server->dns_host, (unsigned)server->dns_port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->udp_fd, LT_FD_READABLE, af_udp_cb, server,
                     &server->udp_watch);
    if (rc != 0) {
        return rc;
    }
    rc = lt_tcp_listen(server->dns_host, server->dns_port, 64, &server->tcp_fd);
    if (rc != 0) {
        lt_log_warn("adfilterd DNS TCP listen unavailable on %s:%u: %s",
                    server->dns_host, (unsigned)server->dns_port, lt_strerror(rc));
        rc = 0;
    } else {
        rc = lt_fd_watch(server->loop, server->tcp_fd, LT_FD_READABLE, af_accept_cb, server,
                         &server->tcp_watch);
        if (rc != 0) {
            return rc;
        }
    }
    rc = lt_tcp_listen(server->web_host, server->web_port, 128, &server->http_fd);
    if (rc != 0) {
        lt_log_error("adfilterd Web listen failed on %s:%u: %s",
                     server->web_host, (unsigned)server->web_port, lt_strerror(rc));
        return rc;
    }
    rc = lt_fd_watch(server->loop, server->http_fd, LT_FD_READABLE, af_accept_cb, server,
                     &server->http_watch);
    if (rc != 0) {
        return rc;
    }
    rc = lt_timer_new(server->loop, 1000u, 2000u, af_tick_cb, server, &server->tick_timer);
    if (rc != 0) {
        return rc;
    }
    (void)lt_daemon_install_stop_signals(server->loop, &server->sigint_watch, &server->sigterm_watch);
    lt_log_info("adfilterd Web listening on http://%s:%u", server->web_host, (unsigned)server->web_port);
    lt_log_info("adfilterd DNS listening on %s:%u", server->dns_host, (unsigned)server->dns_port);
    return lt_loop_run(server->loop);
}

static void af_server_cleanup(af_server_t *server)
{
    while (server->clients != NULL) {
        af_client_destroy(server->clients);
    }
    lt_timer_free(server->tick_timer);
    lt_signal_free(server->sigint_watch);
    lt_signal_free(server->sigterm_watch);
    lt_fd_free(server->http_watch);
    lt_fd_free(server->udp_watch);
    lt_fd_free(server->tcp_watch);
    if (server->http_fd >= 0) {
        close(server->http_fd);
    }
    if (server->udp_fd >= 0) {
        close(server->udp_fd);
    }
    if (server->tcp_fd >= 0) {
        close(server->tcp_fd);
    }
    lt_cache_free(server->cache);
    lt_loop_free(server->loop);
    af_core_free(&server->core);
}

static int af_run_serve(int argc, char **argv)
{
    af_server_t server;
    af_config_t config;
    const char *config_path = NULL;
    int i;
    int rc;

    af_server_defaults(&server);
    af_config_defaults(&config);
    rc = af_core_init(&server.core, &config);
    if (rc != 0) {
        return rc;
    }
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = af_arg_value(argc, argv, &i, "--config")) != NULL) {
            config_path = value;
        } else if ((value = af_arg_value(argc, argv, &i, "--mode")) != NULL) {
            if (strcmp(value, "gateway") == 0) {
                af_copy(server.dns_host, sizeof(server.dns_host), "0.0.0.0");
                server.dns_port = 53u;
            }
        } else if ((value = af_arg_value(argc, argv, &i, "--web-bind")) != NULL ||
                   (value = af_arg_value(argc, argv, &i, "--bind")) != NULL) {
            af_copy(server.web_host, sizeof(server.web_host), value);
        } else if ((value = af_arg_value(argc, argv, &i, "--web-port")) != NULL ||
                   (value = af_arg_value(argc, argv, &i, "--port")) != NULL) {
            if (af_parse_u16(value, &server.web_port) != 0) {
                return -EINVAL;
            }
        } else if ((value = af_arg_value(argc, argv, &i, "--dns-bind")) != NULL) {
            af_copy(server.dns_host, sizeof(server.dns_host), value);
        } else if ((value = af_arg_value(argc, argv, &i, "--dns-port")) != NULL) {
            if (af_parse_u16(value, &server.dns_port) != 0) {
                return -EINVAL;
            }
        } else if ((value = af_arg_value(argc, argv, &i, "--upstream")) != NULL) {
            af_copy(server.core.config.upstream, sizeof(server.core.config.upstream), value);
        } else if ((value = af_arg_value(argc, argv, &i, "--token")) != NULL) {
            rc = af_apply_token(&server, value);
            if (rc != 0) {
                return rc;
            }
        } else if ((value = af_arg_value(argc, argv, &i, "--rule")) != NULL) {
            rc = af_core_add_rule(&server.core, value, "cli");
            if (rc != 0) {
                return rc;
            }
        } else if ((value = af_arg_value(argc, argv, &i, "--rules-file")) != NULL) {
            rc = af_load_rules_file(&server.core, value);
            if (rc != 0) {
                return rc;
            }
        } else if ((value = af_arg_value(argc, argv, &i, "--list")) != NULL) {
            rc = af_core_add_list(&server.core, "cli", value, true);
            if (rc != 0) {
                return rc;
            }
        } else if (strcmp(argv[i], "--help") == 0) {
            af_usage(stdout, argv[0]);
            return 0;
        } else {
            af_usage(stderr, argv[0]);
            return -EINVAL;
        }
    }
    if (config_path != NULL) {
        rc = af_apply_config(&server, config_path);
        if (rc != 0) {
            return rc;
        }
    }
    if (!server.token_enabled &&
        (strcmp(server.web_host, "0.0.0.0") == 0 || strcmp(server.web_host, "::") == 0)) {
        rc = af_apply_token(&server, "auto");
        if (rc != 0) {
            return rc;
        }
    }
    (void)af_update_lists(&server.core);
    rc = af_server_start(&server);
    af_server_cleanup(&server);
    return rc;
}

static int af_run_test(int argc, char **argv)
{
    af_core_t core;
    af_config_t config;
    const char *domain = NULL;
    af_match_t match;
    af_decision_t decision;
    int i;
    int rc;

    if (argc < 3) {
        return -EINVAL;
    }
    domain = argv[2];
    af_config_defaults(&config);
    rc = af_core_init(&core, &config);
    if (rc != 0) {
        return rc;
    }
    for (i = 3; i < argc; i++) {
        const char *value;
        if ((value = af_arg_value(argc, argv, &i, "--rule")) != NULL) {
            rc = af_core_add_rule(&core, value, "cli");
        } else if ((value = af_arg_value(argc, argv, &i, "--rules-file")) != NULL) {
            rc = af_load_rules_file(&core, value);
        } else if ((value = af_arg_value(argc, argv, &i, "--list")) != NULL) {
            rc = af_core_add_list(&core, "cli", value, true);
        } else {
            rc = 0;
        }
        if (rc != 0) {
            af_core_free(&core);
            return rc;
        }
    }
    (void)af_update_lists(&core);
    decision = af_core_match(&core, domain, &match);
    printf("{\"domain\":\"%s\",\"normalized\":\"%s\",\"decision\":\"%s\",\"rule\":\"%s\",\"source\":\"%s\"}\n",
           domain, match.normalized, af_decision_name(decision), match.rule, match.source);
    af_core_free(&core);
    return 0;
}

static int af_write_output(const char *path, lt_buf_t *body)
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

static int af_run_update_lists(int argc, char **argv)
{
    af_core_t core;
    af_config_t config;
    lt_buf_t *json = NULL;
    const char *output = NULL;
    int i;
    int rc;

    af_config_defaults(&config);
    rc = af_core_init(&core, &config);
    if (rc != 0) {
        return rc;
    }
    for (i = 2; i < argc; i++) {
        const char *value;
        if ((value = af_arg_value(argc, argv, &i, "--list")) != NULL) {
            rc = af_core_add_list(&core, "cli", value, true);
        } else if ((value = af_arg_value(argc, argv, &i, "--output")) != NULL) {
            output = value;
            rc = 0;
        } else {
            rc = 0;
        }
        if (rc != 0) {
            af_core_free(&core);
            return rc;
        }
    }
    rc = af_update_lists(&core);
    if (rc == 0) {
        rc = lt_buf_new(262144u, &json);
    }
    if (rc == 0) {
        rc = af_core_rules_json(&core, json);
    }
    if (rc == 0) {
        rc = af_write_output(output, json);
    }
    lt_buf_free(json);
    af_core_free(&core);
    return rc;
}

static int af_run_nft(int argc, char **argv)
{
    lt_nft_dns_redirect_options_t options;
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
    lt_nft_dns_redirect_options_defaults(&options);
    for (i = 3; i < argc; i++) {
        const char *value;
        if ((value = af_arg_value(argc, argv, &i, "--lan-if")) != NULL) {
            af_copy(options.lan_if, sizeof(options.lan_if), value);
        } else if ((value = af_arg_value(argc, argv, &i, "--dns-port")) != NULL) {
            (void)af_parse_u16(value, &options.dns_port);
        } else if ((value = af_arg_value(argc, argv, &i, "--redirect-port")) != NULL) {
            (void)af_parse_u16(value, &options.redirect_port);
        } else if (strcmp(argv[i], "--block-dot") == 0) {
            options.block_dot = true;
        }
    }
    rc = lt_nft_dns_redirect_run(action, &options, command, sizeof(command));
    if (rc == 0) {
        fputs(command, stdout);
    }
    return rc;
}

int main(int argc, char **argv)
{
    int rc;

    if (argc < 2 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "help") == 0) {
        af_usage(argc >= 2 ? stdout : stderr, argv[0]);
        return argc >= 2 ? 0 : 1;
    }
    if (strcmp(argv[1], "serve") == 0) {
        rc = af_run_serve(argc, argv);
    } else if (strcmp(argv[1], "test") == 0) {
        rc = af_run_test(argc, argv);
    } else if (strcmp(argv[1], "update-lists") == 0) {
        rc = af_run_update_lists(argc, argv);
    } else if (strcmp(argv[1], "nft") == 0) {
        rc = af_run_nft(argc, argv);
    } else {
        af_usage(stderr, argv[0]);
        rc = -EINVAL;
    }
    if (rc != 0) {
        fprintf(stderr, "adfilterd: %s\n", lt_strerror(rc));
    }
    return rc == 0 ? 0 : 1;
}
