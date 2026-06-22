#include <tools/dns.h>

#include <tools/compat.h>
#include <tools/time.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

static uint16_t lt_dns_get16(const unsigned char *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8u) | p[1]);
}

static uint32_t lt_dns_get32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
           ((uint32_t)p[2] << 8u) | (uint32_t)p[3];
}

static void lt_dns_put16(unsigned char *p, uint16_t value)
{
    p[0] = (unsigned char)(value >> 8u);
    p[1] = (unsigned char)(value & 0xffu);
}

static void lt_dns_put32(unsigned char *p, uint32_t value)
{
    p[0] = (unsigned char)(value >> 24u);
    p[1] = (unsigned char)((value >> 16u) & 0xffu);
    p[2] = (unsigned char)((value >> 8u) & 0xffu);
    p[3] = (unsigned char)(value & 0xffu);
}

const char *lt_dns_type_name(uint16_t type)
{
    switch (type) {
    case LT_DNS_A:
        return "A";
    case LT_DNS_NS:
        return "NS";
    case LT_DNS_CNAME:
        return "CNAME";
    case LT_DNS_SOA:
        return "SOA";
    case LT_DNS_PTR:
        return "PTR";
    case LT_DNS_MX:
        return "MX";
    case LT_DNS_TXT:
        return "TXT";
    case LT_DNS_AAAA:
        return "AAAA";
    case LT_DNS_SRV:
        return "SRV";
    default:
        return "UNKNOWN";
    }
}

uint16_t lt_dns_type_from_name(const char *name)
{
    if (name == NULL) {
        return 0u;
    }
    if (strcasecmp(name, "A") == 0) {
        return LT_DNS_A;
    }
    if (strcasecmp(name, "AAAA") == 0) {
        return LT_DNS_AAAA;
    }
    if (strcasecmp(name, "CNAME") == 0) {
        return LT_DNS_CNAME;
    }
    if (strcasecmp(name, "MX") == 0) {
        return LT_DNS_MX;
    }
    if (strcasecmp(name, "TXT") == 0) {
        return LT_DNS_TXT;
    }
    if (strcasecmp(name, "NS") == 0) {
        return LT_DNS_NS;
    }
    if (strcasecmp(name, "PTR") == 0) {
        return LT_DNS_PTR;
    }
    if (strcasecmp(name, "SRV") == 0) {
        return LT_DNS_SRV;
    }
    if (strcasecmp(name, "SOA") == 0) {
        return LT_DNS_SOA;
    }
    return 0u;
}

static int lt_dns_encode_name(const char *name, unsigned char *out, size_t out_size, size_t *offset)
{
    const char *p = name;
    size_t pos;

    if (name == NULL || out == NULL || offset == NULL || *name == '\0') {
        return -EINVAL;
    }
    pos = *offset;
    while (*p != '\0') {
        const char *dot = strchr(p, '.');
        size_t label_len = dot == NULL ? strlen(p) : (size_t)(dot - p);
        if (label_len == 0u || label_len > 63u) {
            return -EINVAL;
        }
        if (pos + 1u + label_len >= out_size) {
            return -ENOSPC;
        }
        out[pos++] = (unsigned char)label_len;
        memcpy(out + pos, p, label_len);
        pos += label_len;
        if (dot == NULL) {
            break;
        }
        p = dot + 1;
    }
    if (pos >= out_size) {
        return -ENOSPC;
    }
    out[pos++] = 0u;
    *offset = pos;
    return 0;
}

int lt_dns_build_query(const char *name, uint16_t type, uint16_t id,
                       unsigned char *out, size_t out_size, size_t *out_len)
{
    size_t pos = 12u;
    int rc;

    if (name == NULL || out == NULL || out_len == NULL || out_size < 17u || type == 0u) {
        return -EINVAL;
    }
    memset(out, 0, out_size);
    lt_dns_put16(out, id);
    lt_dns_put16(out + 2u, 0x0100u);
    lt_dns_put16(out + 4u, 1u);
    rc = lt_dns_encode_name(name, out, out_size, &pos);
    if (rc != 0) {
        return rc;
    }
    if (pos + 4u > out_size) {
        return -ENOSPC;
    }
    lt_dns_put16(out + pos, type);
    lt_dns_put16(out + pos + 2u, 1u);
    pos += 4u;
    *out_len = pos;
    return 0;
}

static int lt_dns_decode_name(const unsigned char *data, size_t len, size_t *offset,
                              char *out, size_t out_size)
{
    size_t pos;
    size_t out_pos = 0u;
    size_t jumps = 0u;
    bool jumped = false;

    if (data == NULL || offset == NULL || out == NULL || out_size == 0u || *offset >= len) {
        return -EINVAL;
    }
    pos = *offset;
    out[0] = '\0';
    for (;;) {
        unsigned char c;
        if (pos >= len) {
            return -EINVAL;
        }
        c = data[pos++];
        if (c == 0u) {
            if (!jumped) {
                *offset = pos;
            }
            if (out_pos == 0u) {
                if (out_size < 2u) {
                    return -ENOSPC;
                }
                out[out_pos++] = '.';
            }
            out[out_pos] = '\0';
            return 0;
        }
        if ((c & 0xc0u) == 0xc0u) {
            uint16_t ptr;
            if (pos >= len) {
                return -EINVAL;
            }
            ptr = (uint16_t)(((uint16_t)(c & 0x3fu) << 8u) | data[pos++]);
            if (ptr >= len || ++jumps > 16u) {
                return -EINVAL;
            }
            if (!jumped) {
                *offset = pos;
                jumped = true;
            }
            pos = ptr;
            continue;
        }
        if ((c & 0xc0u) != 0u || c > 63u || pos + c > len) {
            return -EINVAL;
        }
        if (out_pos != 0u) {
            if (out_pos + 1u >= out_size) {
                return -ENOSPC;
            }
            out[out_pos++] = '.';
        }
        if (out_pos + c >= out_size) {
            return -ENOSPC;
        }
        memcpy(out + out_pos, data + pos, c);
        out_pos += c;
        pos += c;
    }
}

static int lt_dns_skip_question(const unsigned char *data, size_t len, size_t *offset)
{
    char name[LT_DNS_NAME_LEN];
    int rc = lt_dns_decode_name(data, len, offset, name, sizeof(name));

    if (rc != 0) {
        return rc;
    }
    if (*offset + 4u > len) {
        return -EINVAL;
    }
    *offset += 4u;
    return 0;
}

int lt_dns_parse_question(const unsigned char *data, size_t len,
                          lt_dns_question_t *out_question)
{
    uint16_t qd;
    size_t offset = 12u;
    int rc;

    if (data == NULL || len < 12u || out_question == NULL) {
        return -EINVAL;
    }
    memset(out_question, 0, sizeof(*out_question));
    qd = lt_dns_get16(data + 4u);
    if (qd == 0u) {
        return -EINVAL;
    }
    out_question->id = lt_dns_get16(data);
    out_question->flags = lt_dns_get16(data + 2u);
    out_question->recursion_desired = (out_question->flags & 0x0100u) != 0u;
    rc = lt_dns_decode_name(data, len, &offset, out_question->name, sizeof(out_question->name));
    if (rc != 0) {
        return rc;
    }
    if (offset + 4u > len) {
        return -EINVAL;
    }
    out_question->type = lt_dns_get16(data + offset);
    out_question->class_id = lt_dns_get16(data + offset + 2u);
    return 0;
}

static int lt_dns_question_end(const unsigned char *data, size_t len, size_t *out_end)
{
    size_t offset = 12u;
    int rc;

    if (data == NULL || out_end == NULL || len < 12u || lt_dns_get16(data + 4u) == 0u) {
        return -EINVAL;
    }
    rc = lt_dns_skip_question(data, len, &offset);
    if (rc != 0) {
        return rc;
    }
    *out_end = offset;
    return 0;
}

int lt_dns_build_response(const unsigned char *query, size_t query_len, int rcode,
                          const char *addr4, const char *addr6, uint32_t ttl,
                          unsigned char *out, size_t out_size, size_t *out_len)
{
    lt_dns_question_t question;
    size_t qend;
    size_t pos;
    uint16_t flags;
    uint16_t ancount = 0u;
    unsigned char rdata[16];
    size_t rdata_len = 0u;
    int family = 0;

    if (query == NULL || out == NULL || out_len == NULL || query_len < 12u || out_size < 12u) {
        return -EINVAL;
    }
    if (rcode < 0 || rcode > 15) {
        return -EINVAL;
    }
    if (lt_dns_parse_question(query, query_len, &question) != 0 ||
        lt_dns_question_end(query, query_len, &qend) != 0) {
        return -EINVAL;
    }
    if (qend > out_size) {
        return -ENOSPC;
    }
    memcpy(out, query, qend);
    flags = (uint16_t)(0x8000u | 0x0080u | (question.recursion_desired ? 0x0100u : 0u) | (uint16_t)rcode);
    lt_dns_put16(out + 2u, flags);
    lt_dns_put16(out + 4u, 1u);
    lt_dns_put16(out + 6u, 0u);
    lt_dns_put16(out + 8u, 0u);
    lt_dns_put16(out + 10u, 0u);
    pos = qend;
    if (rcode == 0 && question.class_id == LT_DNS_CLASS_IN && question.type == LT_DNS_A && addr4 != NULL &&
        inet_pton(AF_INET, addr4, rdata) == 1) {
        rdata_len = 4u;
        family = AF_INET;
    } else if (rcode == 0 && question.class_id == LT_DNS_CLASS_IN && question.type == LT_DNS_AAAA && addr6 != NULL &&
               inet_pton(AF_INET6, addr6, rdata) == 1) {
        rdata_len = 16u;
        family = AF_INET6;
    }
    if (rdata_len > 0u) {
        if (pos + 12u + rdata_len > out_size) {
            return -ENOSPC;
        }
        out[pos++] = 0xc0u;
        out[pos++] = 0x0cu;
        lt_dns_put16(out + pos, family == AF_INET ? LT_DNS_A : LT_DNS_AAAA);
        pos += 2u;
        lt_dns_put16(out + pos, LT_DNS_CLASS_IN);
        pos += 2u;
        lt_dns_put32(out + pos, ttl);
        pos += 4u;
        lt_dns_put16(out + pos, (uint16_t)rdata_len);
        pos += 2u;
        memcpy(out + pos, rdata, rdata_len);
        pos += rdata_len;
        ancount = 1u;
    }
    lt_dns_put16(out + 6u, ancount);
    *out_len = pos;
    return 0;
}

static int lt_dns_rr_name_data(const unsigned char *data, size_t len, size_t rd_offset,
                               char *out, size_t out_size)
{
    size_t pos = rd_offset;

    return lt_dns_decode_name(data, len, &pos, out, out_size);
}

static int lt_dns_parse_txt(const unsigned char *data, size_t rd_len, char *out, size_t out_size)
{
    size_t pos = 0u;
    size_t out_pos = 0u;

    if (out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    out[0] = '\0';
    while (pos < rd_len) {
        unsigned char n = data[pos++];
        if (pos + n > rd_len) {
            return -EINVAL;
        }
        if (out_pos != 0u) {
            if (out_pos + 1u >= out_size) {
                return -ENOSPC;
            }
            out[out_pos++] = ' ';
        }
        if (out_pos + n >= out_size) {
            return -ENOSPC;
        }
        memcpy(out + out_pos, data + pos, n);
        out_pos += n;
        pos += n;
    }
    out[out_pos] = '\0';
    return 0;
}

static int lt_dns_parse_record_data(const unsigned char *data, size_t len, uint16_t type,
                                    size_t rd_offset, size_t rd_len, char *out, size_t out_size)
{
    if (out == NULL || out_size == 0u || rd_offset + rd_len > len) {
        return -EINVAL;
    }
    out[0] = '\0';
    switch (type) {
    case LT_DNS_A:
        if (rd_len != 4u || inet_ntop(AF_INET, data + rd_offset, out, out_size) == NULL) {
            return -EINVAL;
        }
        return 0;
    case LT_DNS_AAAA:
        if (rd_len != 16u || inet_ntop(AF_INET6, data + rd_offset, out, out_size) == NULL) {
            return -EINVAL;
        }
        return 0;
    case LT_DNS_CNAME:
    case LT_DNS_NS:
    case LT_DNS_PTR:
        return lt_dns_rr_name_data(data, len, rd_offset, out, out_size);
    case LT_DNS_TXT:
        return lt_dns_parse_txt(data + rd_offset, rd_len, out, out_size);
    case LT_DNS_MX:
        if (rd_len < 3u) {
            return -EINVAL;
        }
        {
            char exchange[LT_DNS_NAME_LEN];
            size_t pos = rd_offset + 2u;
            int rc = lt_dns_decode_name(data, len, &pos, exchange, sizeof(exchange));
            if (rc != 0) {
                return rc;
            }
            if (snprintf(out, out_size, "%u %s", (unsigned)lt_dns_get16(data + rd_offset), exchange) >= (int)out_size) {
                return -ENOSPC;
            }
        }
        return 0;
    case LT_DNS_SRV:
        if (rd_len < 7u) {
            return -EINVAL;
        }
        {
            char target[LT_DNS_NAME_LEN];
            size_t pos = rd_offset + 6u;
            int rc = lt_dns_decode_name(data, len, &pos, target, sizeof(target));
            if (rc != 0) {
                return rc;
            }
            if (snprintf(out, out_size, "%u %u %u %s",
                         (unsigned)lt_dns_get16(data + rd_offset),
                         (unsigned)lt_dns_get16(data + rd_offset + 2u),
                         (unsigned)lt_dns_get16(data + rd_offset + 4u),
                         target) >= (int)out_size) {
                return -ENOSPC;
            }
        }
        return 0;
    default:
        if (snprintf(out, out_size, "rdata:%zu", rd_len) >= (int)out_size) {
            return -ENOSPC;
        }
        return 0;
    }
}

int lt_dns_parse_message(const unsigned char *data, size_t len, lt_dns_message_t *out)
{
    uint16_t qd;
    uint16_t an;
    size_t offset = 12u;
    size_t i;

    if (data == NULL || len < 12u || out == NULL) {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    out->id = lt_dns_get16(data);
    out->flags = lt_dns_get16(data + 2u);
    out->rcode = out->flags & 0x000fu;
    qd = lt_dns_get16(data + 4u);
    an = lt_dns_get16(data + 6u);
    for (i = 0u; i < qd; i++) {
        int rc = lt_dns_skip_question(data, len, &offset);
        if (rc != 0) {
            return rc;
        }
    }
    for (i = 0u; i < an; i++) {
        lt_dns_record_t rec;
        uint16_t rd_len;
        int rc;

        memset(&rec, 0, sizeof(rec));
        rc = lt_dns_decode_name(data, len, &offset, rec.name, sizeof(rec.name));
        if (rc != 0) {
            return rc;
        }
        if (offset + 10u > len) {
            return -EINVAL;
        }
        rec.type = lt_dns_get16(data + offset);
        rec.class_id = lt_dns_get16(data + offset + 2u);
        rec.ttl = lt_dns_get32(data + offset + 4u);
        rd_len = lt_dns_get16(data + offset + 8u);
        offset += 10u;
        if (offset + rd_len > len) {
            return -EINVAL;
        }
        rc = lt_dns_parse_record_data(data, len, rec.type, offset, rd_len,
                                      rec.data, sizeof(rec.data));
        if (rc != 0) {
            (void)snprintf(rec.data, sizeof(rec.data), "unparsed:%u", (unsigned)rd_len);
        }
        if (out->answer_count < LT_DNS_MAX_RECORDS) {
            out->answers[out->answer_count++] = rec;
        }
        offset += rd_len;
    }
    return 0;
}

static int lt_dns_read_resolv_conf(char *out, size_t out_size)
{
    FILE *fp;
    char line[256];

    if (out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    out[0] = '\0';
    fp = fopen("/etc/resolv.conf", "r");
    if (fp == NULL) {
        return -errno;
    }
    while (fgets(line, sizeof(line), fp) != NULL) {
        char server[128];
        if (sscanf(line, "nameserver %127s", server) == 1) {
            if (strlen(server) >= out_size) {
                fclose(fp);
                return -ENOSPC;
            }
            strcpy(out, server);
            fclose(fp);
            return 0;
        }
    }
    fclose(fp);
    return -ENOENT;
}

static int lt_dns_socket_addr(const char *server, struct sockaddr_storage *addr, socklen_t *addr_len)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    int rc;

    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_family = AF_UNSPEC;
    rc = getaddrinfo(server, "53", &hints, &res);
    if (rc != 0 || res == NULL) {
        return -EADDRNOTAVAIL;
    }
    if (res->ai_addrlen > sizeof(*addr)) {
        freeaddrinfo(res);
        return -ENOSPC;
    }
    memcpy(addr, res->ai_addr, res->ai_addrlen);
    *addr_len = (socklen_t)res->ai_addrlen;
    freeaddrinfo(res);
    return 0;
}

static int lt_dns_query_udp(const char *server, const unsigned char *query, size_t query_len,
                            uint32_t timeout_ms, unsigned char *response, size_t response_size,
                            size_t *response_len)
{
    struct sockaddr_storage addr;
    socklen_t addr_len = 0;
    struct pollfd pfd;
    int fd;
    int rc;

    rc = lt_dns_socket_addr(server, &addr, &addr_len);
    if (rc != 0) {
        return rc;
    }
    fd = lt_socket_cloexec(addr.ss_family, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -errno;
    }
    if (sendto(fd, query, query_len, 0, (struct sockaddr *)&addr, addr_len) < 0) {
        rc = -errno;
        close(fd);
        return rc;
    }
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    rc = poll(&pfd, 1u, (int)(timeout_ms == 0u ? 3000u : timeout_ms));
    if (rc <= 0) {
        close(fd);
        return rc == 0 ? -ETIMEDOUT : -errno;
    }
    {
        ssize_t n = recv(fd, response, response_size, 0);
        if (n < 0) {
            rc = -errno;
            close(fd);
            return rc;
        }
        *response_len = (size_t)n;
    }
    close(fd);
    return 0;
}

static int lt_dns_query_tcp(const char *server, const unsigned char *query, size_t query_len,
                            uint32_t timeout_ms, unsigned char *response, size_t response_size,
                            size_t *response_len)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *it;
    char prefix[2];
    int rc;

    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    rc = getaddrinfo(server, "53", &hints, &res);
    if (rc != 0) {
        return -EADDRNOTAVAIL;
    }
    prefix[0] = (char)(query_len >> 8u);
    prefix[1] = (char)(query_len & 0xffu);
    for (it = res; it != NULL; it = it->ai_next) {
        struct pollfd pfd;
        int fd = lt_socket_nonblock(it->ai_family, SOCK_STREAM, it->ai_protocol);
        int err = 0;
        socklen_t err_len = sizeof(err);
        size_t sent = 0u;
        unsigned char lenbuf[2];

        if (fd < 0) {
            continue;
        }
        if (connect(fd, it->ai_addr, it->ai_addrlen) != 0 && errno != EINPROGRESS) {
            close(fd);
            continue;
        }
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        rc = poll(&pfd, 1u, (int)(timeout_ms == 0u ? 3000u : timeout_ms));
        if (rc <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0 || err != 0) {
            close(fd);
            continue;
        }
        while (sent < query_len + 2u) {
            const char *base = sent < 2u ? prefix : (const char *)query;
            size_t base_len = sent < 2u ? 2u : query_len;
            size_t base_off = sent < 2u ? sent : sent - 2u;
            ssize_t n = send(fd, base + base_off, base_len - base_off, 0);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            sent += (size_t)n;
        }
        if (sent != query_len + 2u) {
            close(fd);
            continue;
        }
        pfd.events = POLLIN;
        pfd.revents = 0;
        rc = poll(&pfd, 1u, (int)(timeout_ms == 0u ? 3000u : timeout_ms));
        if (rc <= 0 || recv(fd, lenbuf, sizeof(lenbuf), MSG_WAITALL) != (ssize_t)sizeof(lenbuf)) {
            close(fd);
            continue;
        }
        {
            uint16_t nlen = lt_dns_get16(lenbuf);
            if (nlen > response_size) {
                close(fd);
                freeaddrinfo(res);
                return -ENOSPC;
            }
            if (recv(fd, response, nlen, MSG_WAITALL) != (ssize_t)nlen) {
                close(fd);
                continue;
            }
            *response_len = nlen;
        }
        close(fd);
        freeaddrinfo(res);
        return 0;
    }
    freeaddrinfo(res);
    return -ETIMEDOUT;
}

int lt_dns_exchange(const char *server, const unsigned char *query, size_t query_len,
                    uint32_t timeout_ms, bool tcp, unsigned char *response,
                    size_t response_size, size_t *response_len)
{
    char selected_server[128];

    if (query == NULL || query_len == 0u || response == NULL || response_len == NULL) {
        return -EINVAL;
    }
    if (server == NULL || server[0] == '\0') {
        if (lt_dns_read_resolv_conf(selected_server, sizeof(selected_server)) != 0) {
            strcpy(selected_server, "8.8.8.8");
        }
        server = selected_server;
    }
    if (tcp) {
        return lt_dns_query_tcp(server, query, query_len, timeout_ms,
                                response, response_size, response_len);
    }
    return lt_dns_query_udp(server, query, query_len, timeout_ms,
                            response, response_size, response_len);
}

int lt_dns_query(const char *server, const char *name, uint16_t type,
                 uint32_t timeout_ms, bool tcp, lt_dns_message_t *out)
{
    unsigned char query[LT_DNS_MAX_MESSAGE];
    unsigned char response[LT_DNS_MAX_MESSAGE];
    size_t query_len = 0u;
    size_t response_len = 0u;
    int rc;

    if (name == NULL || type == 0u || out == NULL) {
        return -EINVAL;
    }
    rc = lt_dns_build_query(name, type, (uint16_t)(lt_time_monotonic_ms() & 0xffffu),
                            query, sizeof(query), &query_len);
    if (rc != 0) {
        return rc;
    }
    rc = lt_dns_exchange(server, query, query_len, timeout_ms, tcp,
                         response, sizeof(response), &response_len);
    if (rc != 0) {
        return rc;
    }
    return lt_dns_parse_message(response, response_len, out);
}
