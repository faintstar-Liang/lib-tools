#include <tools/net.h>

#include <tools/time.h>

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <inttypes.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void lt_net_snapshot_init(lt_net_snapshot_t *snapshot)
{
    if (snapshot != NULL) {
        memset(snapshot, 0, sizeof(*snapshot));
        snapshot->time_ms = lt_time_wall_ms();
    }
}

int lt_net_read_file(const char *path, char *out, size_t out_size, size_t *out_len)
{
    int fd;
    size_t off = 0u;

    if (path == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -errno;
    }
    while (off + 1u < out_size) {
        ssize_t n = read(fd, out + off, out_size - off - 1u);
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
        off += (size_t)n;
    }
    close(fd);
    out[off] = '\0';
    if (out_len != NULL) {
        *out_len = off;
    }
    return 0;
}

static char *lt_net_trim(char *text)
{
    char *end;

    while (*text != '\0' && isspace((unsigned char)*text)) {
        text++;
    }
    end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) {
        end--;
    }
    *end = '\0';
    return text;
}

static int lt_net_read_text_attr(const char *iface, const char *attr, char *out, size_t out_size)
{
    char path[256];
    size_t len = 0u;
    int rc;

    if (iface == NULL || attr == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    (void)snprintf(path, sizeof(path), "/sys/class/net/%s/%s", iface, attr);
    rc = lt_net_read_file(path, out, out_size, &len);
    if (rc != 0) {
        out[0] = '\0';
        return rc;
    }
    while (len > 0u && (out[len - 1u] == '\n' || out[len - 1u] == '\r' || out[len - 1u] == ' ')) {
        out[--len] = '\0';
    }
    return 0;
}

static int lt_net_read_int_attr(const char *iface, const char *attr, int *out_value)
{
    char text[64];
    char *end = NULL;
    long value;
    int rc;

    if (out_value == NULL) {
        return -EINVAL;
    }
    *out_value = -1;
    rc = lt_net_read_text_attr(iface, attr, text, sizeof(text));
    if (rc != 0) {
        return rc;
    }
    value = strtol(text, &end, 10);
    if (end == text) {
        return -EINVAL;
    }
    *out_value = (int)value;
    return 0;
}

static void lt_net_fill_sysfs(lt_net_iface_t *iface)
{
    char path[256];
    char link[256];
    ssize_t n;

    iface->ifindex = -1;
    iface->mtu = -1;
    iface->carrier = -1;
    iface->speed_mbps = -1;
    (void)lt_net_read_int_attr(iface->name, "ifindex", &iface->ifindex);
    (void)lt_net_read_int_attr(iface->name, "mtu", &iface->mtu);
    (void)lt_net_read_int_attr(iface->name, "carrier", &iface->carrier);
    (void)lt_net_read_int_attr(iface->name, "speed", &iface->speed_mbps);
    (void)lt_net_read_text_attr(iface->name, "operstate", iface->operstate, sizeof(iface->operstate));
    (void)lt_net_read_text_attr(iface->name, "duplex", iface->duplex, sizeof(iface->duplex));
    (void)lt_net_read_text_attr(iface->name, "address", iface->mac, sizeof(iface->mac));
    (void)lt_net_read_text_attr(iface->name, "type", iface->type, sizeof(iface->type));
    (void)snprintf(path, sizeof(path), "/sys/class/net/%s/device/driver", iface->name);
    n = readlink(path, link, sizeof(link) - 1u);
    if (n >= 0) {
        char *slash;
        link[n] = '\0';
        slash = strrchr(link, '/');
        strncpy(iface->driver, slash == NULL ? link : slash + 1, sizeof(iface->driver) - 1u);
        iface->driver[sizeof(iface->driver) - 1u] = '\0';
    }
}

static lt_net_iface_t *lt_net_find_iface(lt_net_snapshot_t *snapshot, const char *name)
{
    size_t i;

    if (snapshot == NULL || name == NULL) {
        return NULL;
    }
    for (i = 0u; i < snapshot->interface_count; i++) {
        if (strcmp(snapshot->interfaces[i].name, name) == 0) {
            return &snapshot->interfaces[i];
        }
    }
    return NULL;
}

static int lt_net_prefix_bits(const unsigned char *mask, size_t len)
{
    size_t i;
    int bits = 0;

    if (mask == NULL) {
        return -1;
    }
    for (i = 0u; i < len; i++) {
        unsigned char byte = mask[i];
        int b;
        for (b = 7; b >= 0; b--) {
            if ((byte & (1u << (unsigned)b)) == 0u) {
                return bits;
            }
            bits++;
        }
    }
    return bits;
}

static void lt_net_append_text(char *dst, size_t dst_size, const char *text)
{
    size_t len;

    if (dst == NULL || dst_size == 0u || text == NULL || text[0] == '\0') {
        return;
    }
    len = strlen(dst);
    if (len + 1u >= dst_size) {
        return;
    }
    if (len > 0u) {
        (void)snprintf(dst + len, dst_size - len, ",%s", text);
    } else {
        (void)snprintf(dst, dst_size, "%s", text);
    }
}

static void lt_net_fill_addresses(lt_net_snapshot_t *snapshot)
{
    struct ifaddrs *addrs = NULL;
    struct ifaddrs *ifa;

    if (snapshot == NULL || getifaddrs(&addrs) != 0) {
        return;
    }
    for (ifa = addrs; ifa != NULL; ifa = ifa->ifa_next) {
        lt_net_iface_t *iface;
        char addr[INET6_ADDRSTRLEN];
        char entry[96];
        int prefix = -1;

        if (ifa->ifa_name == NULL || ifa->ifa_addr == NULL) {
            continue;
        }
        iface = lt_net_find_iface(snapshot, ifa->ifa_name);
        if (iface == NULL) {
            continue;
        }
        if (ifa->ifa_addr->sa_family == AF_INET) {
            const struct sockaddr_in *sin = (const struct sockaddr_in *)ifa->ifa_addr;
            if (inet_ntop(AF_INET, &sin->sin_addr, addr, sizeof(addr)) == NULL) {
                continue;
            }
            if (ifa->ifa_netmask != NULL) {
                const struct sockaddr_in *mask = (const struct sockaddr_in *)ifa->ifa_netmask;
                prefix = lt_net_prefix_bits((const unsigned char *)&mask->sin_addr, sizeof(mask->sin_addr));
            }
        } else if (ifa->ifa_addr->sa_family == AF_INET6) {
            const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)ifa->ifa_addr;
            if (inet_ntop(AF_INET6, &sin6->sin6_addr, addr, sizeof(addr)) == NULL) {
                continue;
            }
            if (ifa->ifa_netmask != NULL) {
                const struct sockaddr_in6 *mask6 = (const struct sockaddr_in6 *)ifa->ifa_netmask;
                prefix = lt_net_prefix_bits((const unsigned char *)&mask6->sin6_addr, sizeof(mask6->sin6_addr));
            }
        } else {
            continue;
        }
        if (prefix >= 0) {
            (void)snprintf(entry, sizeof(entry), "%s/%d", addr, prefix);
        } else {
            (void)snprintf(entry, sizeof(entry), "%s", addr);
        }
        lt_net_append_text(iface->addresses, sizeof(iface->addresses), entry);
    }
    freeifaddrs(addrs);
}

static void lt_net_fill_default_routes(lt_net_snapshot_t *snapshot)
{
    char *buf;
    const char *cursor;

    if (snapshot == NULL) {
        return;
    }
    buf = (char *)malloc(256u * 1024u);
    if (buf == NULL) {
        return;
    }
    if (lt_net_read_file("/proc/net/route", buf, 256u * 1024u, NULL) != 0) {
        free(buf);
        return;
    }
    cursor = buf;
    while (*cursor != '\0') {
        const char *nl = strchr(cursor, '\n');
        char line[512];
        char iface_name[LT_NET_NAME_LEN];
        unsigned long dest = 0u;
        unsigned long gateway = 0u;
        unsigned int flags = 0u;
        unsigned int metric = 0u;
        size_t len = nl == NULL ? strlen(cursor) : (size_t)(nl - cursor);

        if (len >= sizeof(line)) {
            len = sizeof(line) - 1u;
        }
        memcpy(line, cursor, len);
        line[len] = '\0';
        if (sscanf(line, "%63s %lx %lx %x %*u %*u %u",
                   iface_name, &dest, &gateway, &flags, &metric) == 5 &&
            dest == 0u && (flags & 0x2u) != 0u) {
            lt_net_iface_t *iface = lt_net_find_iface(snapshot, iface_name);
            if (iface != NULL) {
                (void)snprintf(iface->default_route, sizeof(iface->default_route),
                               "via %lu.%lu.%lu.%lu metric %u",
                               gateway & 0xffu, (gateway >> 8u) & 0xffu,
                               (gateway >> 16u) & 0xffu, (gateway >> 24u) & 0xffu,
                               metric);
            }
        }
        if (nl == NULL) {
            break;
        }
        cursor = nl + 1;
    }
    free(buf);
}

static void lt_net_fill_neighbors(lt_net_snapshot_t *snapshot)
{
    char *buf;
    const char *cursor;

    if (snapshot == NULL) {
        return;
    }
    buf = (char *)malloc(256u * 1024u);
    if (buf == NULL) {
        return;
    }
    if (lt_net_read_file("/proc/net/arp", buf, 256u * 1024u, NULL) != 0) {
        free(buf);
        return;
    }
    cursor = buf;
    while (*cursor != '\0') {
        const char *nl = strchr(cursor, '\n');
        char line[512];
        char ip[64];
        char mac[64];
        char dev[LT_NET_NAME_LEN];
        size_t len = nl == NULL ? strlen(cursor) : (size_t)(nl - cursor);

        if (len >= sizeof(line)) {
            len = sizeof(line) - 1u;
        }
        memcpy(line, cursor, len);
        line[len] = '\0';
        if (sscanf(line, "%63s %*s %*s %63s %*s %63s", ip, mac, dev) == 3) {
            lt_net_iface_t *iface = lt_net_find_iface(snapshot, dev);
            if (iface != NULL && strchr(ip, '.') != NULL && strchr(mac, ':') != NULL) {
                char entry[160];
                (void)snprintf(entry, sizeof(entry), "%s(%s)", ip, mac);
                lt_net_append_text(iface->neighbors, sizeof(iface->neighbors), entry);
            }
        }
        if (nl == NULL) {
            break;
        }
        cursor = nl + 1;
    }
    free(buf);
}

int lt_net_parse_proc_net_dev(const char *text, lt_net_snapshot_t *snapshot)
{
    const char *cursor;
    char line[1024];

    if (text == NULL || snapshot == NULL) {
        return -EINVAL;
    }
    cursor = text;
    while (*cursor != '\0') {
        const char *nl = strchr(cursor, '\n');
        size_t len = nl == NULL ? strlen(cursor) : (size_t)(nl - cursor);
        char *colon;
        char *name;

        if (len >= sizeof(line)) {
            len = sizeof(line) - 1u;
        }
        memcpy(line, cursor, len);
        line[len] = '\0';
        colon = strchr(line, ':');
        if (colon != NULL && snapshot->interface_count < LT_NET_MAX_INTERFACES) {
            lt_net_iface_t *iface = &snapshot->interfaces[snapshot->interface_count];
            memset(iface, 0, sizeof(*iface));
            *colon = '\0';
            name = lt_net_trim(line);
            (void)snprintf(iface->name, sizeof(iface->name), "%s", name);
            if (sscanf(colon + 1,
                       "%" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64
                       " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64,
                       &iface->stats.rx_bytes, &iface->stats.rx_packets,
                       &iface->stats.rx_errors, &iface->stats.rx_drops,
                       &iface->stats.rx_fifo, &iface->stats.rx_frame,
                       &iface->stats.rx_compressed, &iface->stats.rx_multicast,
                       &iface->stats.tx_bytes, &iface->stats.tx_packets,
                       &iface->stats.tx_errors, &iface->stats.tx_drops,
                       &iface->stats.tx_fifo, &iface->stats.tx_colls,
                       &iface->stats.tx_carrier, &iface->stats.tx_compressed) == 16) {
                snapshot->interface_count++;
            }
        }
        if (nl == NULL) {
            break;
        }
        cursor = nl + 1;
    }
    return 0;
}

static void lt_net_set_proto_value(lt_net_proto_counters_t *proto, const char *section,
                                   const char *key, uint64_t value)
{
    if (strcmp(section, "Tcp") == 0) {
        if (strcmp(key, "ActiveOpens") == 0) {
            proto->tcp_active_opens = value;
        } else if (strcmp(key, "PassiveOpens") == 0) {
            proto->tcp_passive_opens = value;
        } else if (strcmp(key, "AttemptFails") == 0) {
            proto->tcp_attempt_fails = value;
        } else if (strcmp(key, "EstabResets") == 0) {
            proto->tcp_estab_resets = value;
        } else if (strcmp(key, "CurrEstab") == 0) {
            proto->tcp_curr_estab = value;
        } else if (strcmp(key, "RetransSegs") == 0) {
            proto->tcp_retrans_segs = value;
        } else if (strcmp(key, "InSegs") == 0) {
            proto->tcp_in_segs = value;
        } else if (strcmp(key, "OutSegs") == 0) {
            proto->tcp_out_segs = value;
        }
    } else if (strcmp(section, "Udp") == 0 || strcmp(section, "UdpLite") == 0) {
        if (strcmp(key, "InDatagrams") == 0) {
            proto->udp_in_datagrams = value;
        } else if (strcmp(key, "NoPorts") == 0) {
            proto->udp_no_ports = value;
        } else if (strcmp(key, "InErrors") == 0) {
            proto->udp_in_errors = value;
        } else if (strcmp(key, "OutDatagrams") == 0) {
            proto->udp_out_datagrams = value;
        }
    } else if (strcmp(section, "Ip") == 0 || strcmp(section, "IpExt") == 0) {
        if (strcmp(key, "InReceives") == 0) {
            proto->ip_in_receives = value;
        } else if (strcmp(key, "OutRequests") == 0) {
            proto->ip_out_requests = value;
        } else if (strcmp(key, "InDiscards") == 0) {
            proto->ip_in_discards = value;
        } else if (strcmp(key, "OutDiscards") == 0) {
            proto->ip_out_discards = value;
        }
    }
}

static int lt_net_parse_proto_pair(const char *header_line, const char *value_line,
                                   lt_net_proto_counters_t *proto)
{
    char headers[4096];
    char values[4096];
    char section[64];
    char *save_h = NULL;
    char *save_v = NULL;
    char *tok_h;
    char *tok_v;

    if (strlen(header_line) >= sizeof(headers) || strlen(value_line) >= sizeof(values)) {
        return -ENOSPC;
    }
    strcpy(headers, header_line);
    strcpy(values, value_line);
    tok_h = strtok_r(headers, " \t\r\n", &save_h);
    tok_v = strtok_r(values, " \t\r\n", &save_v);
    if (tok_h == NULL || tok_v == NULL) {
        return 0;
    }
    (void)snprintf(section, sizeof(section), "%s", tok_h);
    if (section[strlen(section) - 1u] == ':') {
        section[strlen(section) - 1u] = '\0';
    }
    for (;;) {
        char *end = NULL;
        uint64_t value;
        tok_h = strtok_r(NULL, " \t\r\n", &save_h);
        tok_v = strtok_r(NULL, " \t\r\n", &save_v);
        if (tok_h == NULL || tok_v == NULL) {
            break;
        }
        value = strtoull(tok_v, &end, 10);
        if (end != tok_v) {
            lt_net_set_proto_value(proto, section, tok_h, value);
        }
    }
    return 0;
}

int lt_net_parse_snmp(const char *text, lt_net_proto_counters_t *out_proto)
{
    const char *cursor;
    char previous[4096] = "";

    if (text == NULL || out_proto == NULL) {
        return -EINVAL;
    }
    cursor = text;
    while (*cursor != '\0') {
        const char *nl = strchr(cursor, '\n');
        char line[4096];
        size_t len = nl == NULL ? strlen(cursor) : (size_t)(nl - cursor);

        if (len >= sizeof(line)) {
            len = sizeof(line) - 1u;
        }
        memcpy(line, cursor, len);
        line[len] = '\0';
        if (previous[0] != '\0') {
            char prev_section[64];
            char this_section[64];
            (void)sscanf(previous, "%63s", prev_section);
            (void)sscanf(line, "%63s", this_section);
            if (strcmp(prev_section, this_section) == 0) {
                (void)lt_net_parse_proto_pair(previous, line, out_proto);
                previous[0] = '\0';
            } else {
                (void)snprintf(previous, sizeof(previous), "%s", line);
            }
        } else {
            (void)snprintf(previous, sizeof(previous), "%s", line);
        }
        if (nl == NULL) {
            break;
        }
        cursor = nl + 1;
    }
    return 0;
}

int lt_net_parse_sockstat(const char *text, lt_net_sockstat_t *out_sockstat)
{
    const char *cursor;

    if (text == NULL || out_sockstat == NULL) {
        return -EINVAL;
    }
    memset(out_sockstat, 0, sizeof(*out_sockstat));
    cursor = text;
    while (*cursor != '\0') {
        const char *nl = strchr(cursor, '\n');
        char line[512];
        char *save = NULL;
        char *section;
        char *key;
        size_t len = nl == NULL ? strlen(cursor) : (size_t)(nl - cursor);

        if (len >= sizeof(line)) {
            len = sizeof(line) - 1u;
        }
        memcpy(line, cursor, len);
        line[len] = '\0';
        section = strtok_r(line, " \t\r\n", &save);
        if (section != NULL) {
            while ((key = strtok_r(NULL, " \t\r\n", &save)) != NULL) {
                char *value_text = strtok_r(NULL, " \t\r\n", &save);
                uint64_t value;
                if (value_text == NULL) {
                    break;
                }
                value = strtoull(value_text, NULL, 10);
                if (strcmp(section, "sockets:") == 0 && strcmp(key, "used") == 0) {
                    out_sockstat->sockets_used = value;
                } else if (strcmp(section, "TCP:") == 0 && strcmp(key, "inuse") == 0) {
                    out_sockstat->tcp_inuse = value;
                } else if (strcmp(section, "TCP:") == 0 && strcmp(key, "orphan") == 0) {
                    out_sockstat->tcp_orphan = value;
                } else if (strcmp(section, "TCP:") == 0 && strcmp(key, "tw") == 0) {
                    out_sockstat->tcp_tw = value;
                } else if (strcmp(section, "TCP:") == 0 && strcmp(key, "alloc") == 0) {
                    out_sockstat->tcp_alloc = value;
                } else if (strcmp(section, "UDP:") == 0 && strcmp(key, "inuse") == 0) {
                    out_sockstat->udp_inuse = value;
                } else if (strcmp(section, "RAW:") == 0 && strcmp(key, "inuse") == 0) {
                    out_sockstat->raw_inuse = value;
                } else if (strcmp(section, "FRAG:") == 0 && strcmp(key, "inuse") == 0) {
                    out_sockstat->frag_inuse = value;
                }
            }
        }
        if (nl == NULL) {
            break;
        }
        cursor = nl + 1;
    }
    return 0;
}

int lt_net_parse_softnet_stat(const char *text, lt_net_softnet_t *out_softnet)
{
    const char *cursor;

    if (text == NULL || out_softnet == NULL) {
        return -EINVAL;
    }
    memset(out_softnet, 0, sizeof(*out_softnet));
    cursor = text;
    while (*cursor != '\0') {
        const char *nl = strchr(cursor, '\n');
        char line[512];
        unsigned long long processed = 0u;
        unsigned long long dropped = 0u;
        unsigned long long squeezed = 0u;
        size_t len = nl == NULL ? strlen(cursor) : (size_t)(nl - cursor);

        if (len >= sizeof(line)) {
            len = sizeof(line) - 1u;
        }
        memcpy(line, cursor, len);
        line[len] = '\0';
        if (sscanf(line, "%llx %llx %llx", &processed, &dropped, &squeezed) == 3) {
            out_softnet->processed += (uint64_t)processed;
            out_softnet->dropped += (uint64_t)dropped;
            out_softnet->squeezed += (uint64_t)squeezed;
        }
        if (nl == NULL) {
            break;
        }
        cursor = nl + 1;
    }
    return 0;
}

int lt_net_parse_conntrack_count(const char *count_text, const char *max_text,
                                 lt_net_conntrack_t *out_conntrack)
{
    if (out_conntrack == NULL) {
        return -EINVAL;
    }
    memset(out_conntrack, 0, sizeof(*out_conntrack));
    if (count_text == NULL || max_text == NULL) {
        out_conntrack->available = false;
        return -ENOTSUP;
    }
    out_conntrack->available = true;
    out_conntrack->count = strtoull(count_text, NULL, 10);
    out_conntrack->max = strtoull(max_text, NULL, 10);
    return 0;
}

int lt_net_parse_nf_conntrack(const char *text, lt_net_conntrack_t *conntrack)
{
    const char *cursor;

    if (text == NULL || conntrack == NULL) {
        return -EINVAL;
    }
    conntrack->available = true;
    cursor = text;
    while (*cursor != '\0') {
        const char *nl = strchr(cursor, '\n');
        char line[1024];
        size_t len = nl == NULL ? strlen(cursor) : (size_t)(nl - cursor);

        if (len >= sizeof(line)) {
            len = sizeof(line) - 1u;
        }
        memcpy(line, cursor, len);
        line[len] = '\0';
        if (strstr(line, " tcp ") != NULL || strstr(line, " tcp\t") != NULL) {
            conntrack->tcp++;
        } else if (strstr(line, " udp ") != NULL || strstr(line, " udp\t") != NULL) {
            conntrack->udp++;
        } else if (strstr(line, " icmp ") != NULL || strstr(line, " icmp\t") != NULL) {
            conntrack->icmp++;
        } else if (line[0] != '\0') {
            conntrack->other++;
        }
        if (nl == NULL) {
            break;
        }
        cursor = nl + 1;
    }
    return 0;
}

int lt_net_collect(lt_net_snapshot_t *out_snapshot)
{
    char *buf;
    int rc;
    size_t i;

    if (out_snapshot == NULL) {
        return -EINVAL;
    }
    lt_net_snapshot_init(out_snapshot);
    buf = (char *)malloc(1024u * 1024u);
    if (buf == NULL) {
        return -ENOMEM;
    }
    rc = lt_net_read_file("/proc/net/dev", buf, 1024u * 1024u, NULL);
    if (rc == 0) {
        (void)lt_net_parse_proc_net_dev(buf, out_snapshot);
    }
    for (i = 0u; i < out_snapshot->interface_count; i++) {
        lt_net_fill_sysfs(&out_snapshot->interfaces[i]);
    }
    lt_net_fill_addresses(out_snapshot);
    lt_net_fill_default_routes(out_snapshot);
    lt_net_fill_neighbors(out_snapshot);
    if (lt_net_read_file("/proc/net/snmp", buf, 1024u * 1024u, NULL) == 0) {
        (void)lt_net_parse_snmp(buf, &out_snapshot->proto);
    }
    if (lt_net_read_file("/proc/net/netstat", buf, 1024u * 1024u, NULL) == 0) {
        (void)lt_net_parse_snmp(buf, &out_snapshot->proto);
    }
    if (lt_net_read_file("/proc/net/sockstat", buf, 1024u * 1024u, NULL) == 0) {
        (void)lt_net_parse_sockstat(buf, &out_snapshot->sockstat);
    }
    if (lt_net_read_file("/proc/net/softnet_stat", buf, 1024u * 1024u, NULL) == 0) {
        (void)lt_net_parse_softnet_stat(buf, &out_snapshot->softnet);
    }
    {
        char count[64];
        char maxv[64];
        if (lt_net_read_file("/proc/sys/net/netfilter/nf_conntrack_count", count, sizeof(count), NULL) == 0 &&
            lt_net_read_file("/proc/sys/net/netfilter/nf_conntrack_max", maxv, sizeof(maxv), NULL) == 0) {
            (void)lt_net_parse_conntrack_count(count, maxv, &out_snapshot->conntrack);
        } else {
            out_snapshot->conntrack.available = false;
        }
    }
    if (lt_net_read_file("/proc/net/nf_conntrack", buf, 1024u * 1024u, NULL) == 0 ||
        lt_net_read_file("/proc/net/ip_conntrack", buf, 1024u * 1024u, NULL) == 0) {
        (void)lt_net_parse_nf_conntrack(buf, &out_snapshot->conntrack);
    }
    free(buf);
    return 0;
}
