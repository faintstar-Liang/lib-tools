#include <tools/proto.h>

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static uint16_t lt_proto_be16(const unsigned char *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8u) | p[1]);
}

const char *lt_proto_kind_name(lt_proto_kind_t kind)
{
    switch (kind) {
    case LT_PROTO_KIND_DNS:
        return "dns";
    case LT_PROTO_KIND_HTTP:
        return "http";
    case LT_PROTO_KIND_TLS:
        return "tls";
    case LT_PROTO_KIND_UNKNOWN:
    default:
        return "unknown";
    }
}

void lt_proto_info_init(lt_proto_info_t *info)
{
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
    }
}

static const char *lt_proto_dns_type(uint16_t type)
{
    switch (type) {
    case 1u:
        return "A";
    case 2u:
        return "NS";
    case 5u:
        return "CNAME";
    case 12u:
        return "PTR";
    case 15u:
        return "MX";
    case 16u:
        return "TXT";
    case 28u:
        return "AAAA";
    case 33u:
        return "SRV";
    default:
        return "TYPE";
    }
}

static int lt_proto_parse_dns_name(const unsigned char *data, size_t len, size_t *offset,
                                   char *out, size_t out_size)
{
    size_t p;
    size_t written = 0u;
    size_t jumps = 0u;
    bool jumped = false;

    if (data == NULL || offset == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    p = *offset;
    out[0] = '\0';
    while (p < len) {
        unsigned char label = data[p++];
        if (label == 0u) {
            if (!jumped) {
                *offset = p;
            }
            return 0;
        }
        if ((label & 0xc0u) == 0xc0u) {
            uint16_t ptr;
            if (p >= len || ++jumps > 8u) {
                return -EINVAL;
            }
            ptr = (uint16_t)(((uint16_t)(label & 0x3fu) << 8u) | data[p++]);
            if (!jumped) {
                *offset = p;
                jumped = true;
            }
            p = ptr;
            continue;
        }
        if ((label & 0xc0u) != 0u || p + label > len) {
            return -EINVAL;
        }
        if (written != 0u) {
            if (written + 1u >= out_size) {
                return -ENOSPC;
            }
            out[written++] = '.';
        }
        if (written + label >= out_size) {
            return -ENOSPC;
        }
        memcpy(out + written, data + p, label);
        written += label;
        out[written] = '\0';
        p += label;
    }
    return -EINVAL;
}

static int lt_proto_parse_dns(const unsigned char *payload, size_t len, lt_proto_info_t *out)
{
    size_t offset = 12u;
    uint16_t flags;
    uint16_t qdcount;
    uint16_t qtype;
    int rc;

    if (len < 17u) {
        return -EINVAL;
    }
    flags = lt_proto_be16(payload + 2u);
    qdcount = lt_proto_be16(payload + 4u);
    if (qdcount == 0u) {
        return -EINVAL;
    }
    rc = lt_proto_parse_dns_name(payload, len, &offset, out->dns_name, sizeof(out->dns_name));
    if (rc != 0 || offset + 4u > len) {
        return rc == 0 ? -EINVAL : rc;
    }
    qtype = lt_proto_be16(payload + offset);
    out->kind = LT_PROTO_KIND_DNS;
    out->dns_response = (flags & 0x8000u) != 0u;
    (void)snprintf(out->dns_type, sizeof(out->dns_type), "%s", lt_proto_dns_type(qtype));
    (void)snprintf(out->summary, sizeof(out->summary), "%s %s %s",
                   out->dns_response ? "response" : "query", out->dns_type, out->dns_name);
    return 0;
}

static bool lt_proto_http_token(const char *payload, size_t len, const char *method)
{
    size_t mlen = strlen(method);

    return len > mlen + 1u && memcmp(payload, method, mlen) == 0 && payload[mlen] == ' ';
}

static void lt_proto_copy_until(char *out, size_t out_size, const char *start, size_t max_len,
                                char stop1, char stop2)
{
    size_t i = 0u;

    if (out == NULL || out_size == 0u || start == NULL) {
        return;
    }
    while (i + 1u < out_size && i < max_len && start[i] != '\0' &&
           start[i] != stop1 && start[i] != stop2 && start[i] != '\r' && start[i] != '\n') {
        out[i] = start[i];
        i++;
    }
    out[i] = '\0';
}

static int lt_proto_parse_http(const unsigned char *payload, size_t len, lt_proto_info_t *out)
{
    const char *text = (const char *)payload;
    const char *path;
    const char *line_end;
    const char *host;
    size_t method_len;

    if (!(lt_proto_http_token(text, len, "GET") ||
          lt_proto_http_token(text, len, "POST") ||
          lt_proto_http_token(text, len, "HEAD") ||
          lt_proto_http_token(text, len, "PUT") ||
          lt_proto_http_token(text, len, "PATCH") ||
          lt_proto_http_token(text, len, "DELETE") ||
          lt_proto_http_token(text, len, "OPTIONS"))) {
        return -EINVAL;
    }
    method_len = 0u;
    while (method_len < len && method_len + 1u < sizeof(out->http_method) &&
           text[method_len] != ' ') {
        out->http_method[method_len] = text[method_len];
        method_len++;
    }
    out->http_method[method_len] = '\0';
    path = memchr(text, ' ', len);
    if (path != NULL) {
        path++;
        lt_proto_copy_until(out->http_path, sizeof(out->http_path), path,
                            len - (size_t)(path - text), ' ', '\t');
    }
    line_end = memmem(text, len, "\r\n", 2u);
    (void)line_end;
    host = memmem(text, len, "\r\nHost:", 7u);
    if (host == NULL) {
        host = memmem(text, len, "\nhost:", 6u);
        if (host != NULL) {
            host += 6u;
        }
    } else {
        host += 7u;
    }
    if (host != NULL) {
        while ((size_t)(host - text) < len && (*host == ' ' || *host == '\t')) {
            host++;
        }
        lt_proto_copy_until(out->http_host, sizeof(out->http_host), host,
                            len - (size_t)(host - text), '\r', '\n');
    }
    out->kind = LT_PROTO_KIND_HTTP;
    (void)snprintf(out->summary, sizeof(out->summary), "%.15s %.220s host=%.220s",
                   out->http_method, out->http_path, out->http_host);
    return 0;
}

static int lt_proto_tls_ext_sni(const unsigned char *ext, size_t len, char *out, size_t out_size)
{
    size_t p = 0u;
    uint16_t list_len;
    uint16_t name_len;

    if (len < 5u || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    list_len = lt_proto_be16(ext + p);
    p += 2u;
    if (list_len + 2u > len || p + 3u > len || ext[p] != 0u) {
        return -EINVAL;
    }
    p++;
    name_len = lt_proto_be16(ext + p);
    p += 2u;
    if (p + name_len > len || (size_t)name_len >= out_size) {
        return -EINVAL;
    }
    memcpy(out, ext + p, name_len);
    out[name_len] = '\0';
    return 0;
}

static int lt_proto_tls_ext_alpn(const unsigned char *ext, size_t len, char *out, size_t out_size)
{
    size_t p = 2u;
    size_t written = 0u;

    if (len < 3u || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    out[0] = '\0';
    while (p < len) {
        uint8_t n = ext[p++];
        if (p + n > len) {
            return -EINVAL;
        }
        if (written != 0u && written + 1u < out_size) {
            out[written++] = ',';
        }
        if (written + n >= out_size) {
            return -ENOSPC;
        }
        memcpy(out + written, ext + p, n);
        written += n;
        out[written] = '\0';
        p += n;
    }
    return written == 0u ? -EINVAL : 0;
}

static const char *lt_proto_tls_version(uint16_t version)
{
    switch (version) {
    case 0x0301u:
        return "TLS1.0";
    case 0x0302u:
        return "TLS1.1";
    case 0x0303u:
        return "TLS1.2";
    case 0x0304u:
        return "TLS1.3";
    default:
        return "TLS";
    }
}

static int lt_proto_parse_tls(const unsigned char *payload, size_t len, lt_proto_info_t *out)
{
    size_t p;
    size_t end;
    uint16_t version;
    uint16_t ext_total;
    uint8_t sid_len;
    uint16_t cipher_len;
    uint8_t comp_len;

    if (len < 43u || payload[0] != 0x16u || payload[5] != 0x01u) {
        return -EINVAL;
    }
    version = lt_proto_be16(payload + 9u);
    (void)snprintf(out->tls_version, sizeof(out->tls_version), "%s", lt_proto_tls_version(version));
    p = 43u;
    sid_len = payload[p++];
    if (p + sid_len + 2u > len) {
        return -EINVAL;
    }
    p += sid_len;
    cipher_len = lt_proto_be16(payload + p);
    p += 2u + cipher_len;
    if (p + 1u > len) {
        return -EINVAL;
    }
    comp_len = payload[p++];
    p += comp_len;
    if (p + 2u > len) {
        out->kind = LT_PROTO_KIND_TLS;
        (void)snprintf(out->summary, sizeof(out->summary), "client_hello version=%s",
                       out->tls_version);
        return 0;
    }
    ext_total = lt_proto_be16(payload + p);
    p += 2u;
    end = p + ext_total;
    if (end > len) {
        end = len;
    }
    while (p + 4u <= end) {
        uint16_t type = lt_proto_be16(payload + p);
        uint16_t ext_len = lt_proto_be16(payload + p + 2u);
        p += 4u;
        if (p + ext_len > end) {
            break;
        }
        if (type == 0u) {
            (void)lt_proto_tls_ext_sni(payload + p, ext_len, out->tls_sni, sizeof(out->tls_sni));
        } else if (type == 16u) {
            (void)lt_proto_tls_ext_alpn(payload + p, ext_len, out->tls_alpn, sizeof(out->tls_alpn));
        } else if (type == 43u && ext_len >= 3u) {
            uint16_t selected = lt_proto_be16(payload + p + 1u);
            (void)snprintf(out->tls_version, sizeof(out->tls_version), "%s",
                           lt_proto_tls_version(selected));
        }
        p += ext_len;
    }
    out->kind = LT_PROTO_KIND_TLS;
    (void)snprintf(out->summary, sizeof(out->summary), "client_hello sni=%s alpn=%s version=%s",
                   out->tls_sni, out->tls_alpn, out->tls_version);
    return 0;
}

int lt_proto_parse(const lt_packet_info_t *packet, const void *data, size_t len,
                   lt_proto_info_t *out_info)
{
    const unsigned char *bytes = (const unsigned char *)data;
    const unsigned char *payload;
    size_t payload_len;

    if (packet == NULL || data == NULL || out_info == NULL) {
        return -EINVAL;
    }
    lt_proto_info_init(out_info);
    if (packet->payload_offset >= len || packet->payload_len == 0u) {
        return -ENODATA;
    }
    payload = bytes + packet->payload_offset;
    payload_len = len - packet->payload_offset;
    if (payload_len > packet->payload_len) {
        payload_len = packet->payload_len;
    }
    if (packet->l4 == LT_PACKET_L4_UDP && (packet->src_port == 53u || packet->dst_port == 53u) &&
        lt_proto_parse_dns(payload, payload_len, out_info) == 0) {
        return 0;
    }
    if (packet->l4 == LT_PACKET_L4_TCP && (packet->src_port == 80u || packet->dst_port == 80u ||
        packet->src_port == 8080u || packet->dst_port == 8080u) &&
        lt_proto_parse_http(payload, payload_len, out_info) == 0) {
        return 0;
    }
    if (packet->l4 == LT_PACKET_L4_TCP && (packet->src_port == 443u || packet->dst_port == 443u ||
        packet->src_port == 8443u || packet->dst_port == 8443u) &&
        lt_proto_parse_tls(payload, payload_len, out_info) == 0) {
        return 0;
    }
    return -ENODATA;
}
