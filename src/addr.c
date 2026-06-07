#include <tools/addr.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int lt_addr_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0u || src == NULL) {
        return -EINVAL;
    }
    if (strlen(src) >= dst_size) {
        return -ENOSPC;
    }
    strcpy(dst, src);
    return 0;
}

int lt_addr_parse_hostport(const char *text, uint16_t default_port, lt_addr_hostport_t *out)
{
    const char *colon;
    char host[LT_ADDR_HOST_LEN];
    uint16_t port = default_port;

    if (text == NULL || text[0] == '\0' || out == NULL) {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    if (text[0] == '[') {
        const char *end = strchr(text, ']');
        if (end == NULL || (end[1] != '\0' && end[1] != ':')) {
            return -EINVAL;
        }
        if ((size_t)(end - text - 1) >= sizeof(host)) {
            return -ENOSPC;
        }
        memcpy(host, text + 1, (size_t)(end - text - 1));
        host[end - text - 1] = '\0';
        if (end[1] == ':') {
            unsigned long v;
            char *tail = NULL;
            v = strtoul(end + 2, &tail, 10);
            if (tail == end + 2 || *tail != '\0' || v == 0u || v > 65535u) {
                return -EINVAL;
            }
            port = (uint16_t)v;
        }
    } else {
        colon = strrchr(text, ':');
        if (colon != NULL && strchr(text, ':') == colon) {
            unsigned long v;
            char *tail = NULL;
            if ((size_t)(colon - text) >= sizeof(host)) {
                return -ENOSPC;
            }
            memcpy(host, text, (size_t)(colon - text));
            host[colon - text] = '\0';
            v = strtoul(colon + 1, &tail, 10);
            if (tail == colon + 1 || *tail != '\0' || v == 0u || v > 65535u) {
                return -EINVAL;
            }
            port = (uint16_t)v;
        } else {
            if (lt_addr_copy(host, sizeof(host), text) != 0) {
                return -ENOSPC;
            }
        }
    }
    if (host[0] == '\0' || port == 0u) {
        return -EINVAL;
    }
    (void)lt_addr_copy(out->host, sizeof(out->host), host);
    out->port = port;
    return 0;
}

static bool lt_addr_port_exists(const lt_addr_port_list_t *list, uint16_t port)
{
    size_t i;

    for (i = 0u; i < list->count; i++) {
        if (list->ports[i] == port) {
            return true;
        }
    }
    return false;
}

static int lt_addr_add_port(lt_addr_port_list_t *list, uint16_t port)
{
    if (port == 0u) {
        return -EINVAL;
    }
    if (lt_addr_port_exists(list, port)) {
        return 0;
    }
    if (list->count >= LT_ADDR_MAX_PORTS) {
        return -ENOSPC;
    }
    list->ports[list->count++] = port;
    return 0;
}

int lt_addr_parse_ports(const char *text, lt_addr_port_list_t *out)
{
    char copy[4096];
    char *save = NULL;
    char *tok;

    if (text == NULL || out == NULL) {
        return -EINVAL;
    }
    if (strlen(text) >= sizeof(copy)) {
        return -ENOSPC;
    }
    memset(out, 0, sizeof(*out));
    strcpy(copy, text);
    tok = strtok_r(copy, ",", &save);
    while (tok != NULL) {
        char *dash = strchr(tok, '-');
        char *end = NULL;
        unsigned long first;
        unsigned long last;
        if (dash != NULL) {
            *dash = '\0';
            first = strtoul(tok, &end, 10);
            if (end == tok || *end != '\0') {
                return -EINVAL;
            }
            last = strtoul(dash + 1, &end, 10);
            if (end == dash + 1 || *end != '\0' || first == 0u || last > 65535u || first > last) {
                return -EINVAL;
            }
            while (first <= last) {
                int rc = lt_addr_add_port(out, (uint16_t)first);
                if (rc != 0) {
                    return rc;
                }
                first++;
            }
        } else {
            first = strtoul(tok, &end, 10);
            if (end == tok || *end != '\0' || first == 0u || first > 65535u) {
                return -EINVAL;
            }
            {
                int rc = lt_addr_add_port(out, (uint16_t)first);
                if (rc != 0) {
                    return rc;
                }
            }
        }
        tok = strtok_r(NULL, ",", &save);
    }
    return out->count == 0u ? -EINVAL : 0;
}

int lt_addr_parse_cidr(const char *text, lt_addr_cidr_t *out)
{
    char copy[LT_ADDR_TEXT_LEN];
    char *slash;
    char *end = NULL;
    unsigned long prefix = 32u;
    struct in_addr addr4;
    uint32_t ip;
    uint32_t mask;

    if (text == NULL || out == NULL || text[0] == '\0') {
        return -EINVAL;
    }
    if (strlen(text) >= sizeof(copy)) {
        return -ENOSPC;
    }
    strcpy(copy, text);
    slash = strchr(copy, '/');
    if (slash != NULL) {
        *slash = '\0';
        prefix = strtoul(slash + 1, &end, 10);
        if (end == slash + 1 || *end != '\0' || prefix > 32u) {
            return -EINVAL;
        }
    }
    memset(out, 0, sizeof(*out));
    if (inet_pton(AF_INET, copy, &addr4) != 1) {
        return -EAFNOSUPPORT;
    }
    ip = ntohl(addr4.s_addr);
    mask = prefix == 0u ? 0u : (0xffffffffu << (32u - prefix));
    out->family = AF_INET;
    out->prefix = (uint8_t)prefix;
    out->network_v4 = ip & mask;
    out->broadcast_v4 = out->network_v4 | ~mask;
    out->next_v4 = out->network_v4;
    {
        char prefix_text[4];
        size_t base_len = strlen(copy);
        size_t prefix_len;

        (void)snprintf(prefix_text, sizeof(prefix_text), "%u", (unsigned)prefix);
        prefix_len = strlen(prefix_text);
        if (base_len + 1u + prefix_len + 1u > sizeof(out->text)) {
            return -ENOSPC;
        }
        memcpy(out->text, copy, base_len);
        out->text[base_len] = '/';
        memcpy(out->text + base_len + 1u, prefix_text, prefix_len + 1u);
    }
    return 0;
}

int lt_addr_cidr_next(lt_addr_cidr_t *cidr, char *out, size_t out_size)
{
    struct in_addr addr;

    if (cidr == NULL || out == NULL || out_size == 0u || cidr->family != AF_INET) {
        return -EINVAL;
    }
    if (cidr->next_v4 > cidr->broadcast_v4) {
        return -ENOENT;
    }
    addr.s_addr = htonl(cidr->next_v4++);
    if (inet_ntop(AF_INET, &addr, out, out_size) == NULL) {
        return -ENOSPC;
    }
    return 0;
}

int lt_addr_reverse_name(const char *ip, char *out, size_t out_size)
{
    struct in_addr addr4;
    const unsigned char *b = (const unsigned char *)&addr4.s_addr;

    if (ip == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    if (inet_pton(AF_INET, ip, &addr4) == 1) {
        if (snprintf(out, out_size, "%u.%u.%u.%u.in-addr.arpa", b[3], b[2], b[1], b[0]) >= (int)out_size) {
            return -ENOSPC;
        }
        return 0;
    }
    return -EAFNOSUPPORT;
}

bool lt_addr_is_private(const char *ip)
{
    struct in_addr addr4;
    uint32_t v;

    if (ip == NULL || inet_pton(AF_INET, ip, &addr4) != 1) {
        return false;
    }
    v = ntohl(addr4.s_addr);
    return (v >> 24u) == 10u ||
           (v >> 20u) == 0xac1u ||
           (v >> 16u) == 0xc0a8u ||
           (v >> 24u) == 127u ||
           (v >> 16u) == 0xa9feu;
}
