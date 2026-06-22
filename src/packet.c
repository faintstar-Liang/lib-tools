#include <tools/packet.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#endif

struct lt_packet_sampler {
    int fd;
    size_t snaplen;
    lt_packet_sample_t sample;
};

static uint16_t lt_packet_be16(const unsigned char *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8u) | p[1]);
}

const char *lt_packet_l3_name(lt_packet_l3_t l3)
{
    switch (l3) {
    case LT_PACKET_L3_IPV4:
        return "ipv4";
    case LT_PACKET_L3_IPV6:
        return "ipv6";
    case LT_PACKET_L3_ARP:
        return "arp";
    case LT_PACKET_L3_UNKNOWN:
    default:
        return "unknown";
    }
}

const char *lt_packet_l4_name(lt_packet_l4_t l4)
{
    switch (l4) {
    case LT_PACKET_L4_TCP:
        return "tcp";
    case LT_PACKET_L4_UDP:
        return "udp";
    case LT_PACKET_L4_ICMP:
        return "icmp";
    case LT_PACKET_L4_ICMPV6:
        return "icmpv6";
    case LT_PACKET_L4_UNKNOWN:
    default:
        return "unknown";
    }
}

const char *lt_packet_hook_name(lt_packet_hook_t hook)
{
    switch (hook) {
    case LT_PACKET_HOOK_PACKET:
        return "packet";
    case LT_PACKET_HOOK_INPUT:
        return "input";
    case LT_PACKET_HOOK_FORWARD:
        return "forward";
    case LT_PACKET_HOOK_OUTPUT:
        return "output";
    case LT_PACKET_HOOK_UNKNOWN:
    default:
        return "unknown";
    }
}

const char *lt_packet_stage_name(lt_packet_stage_t stage)
{
    switch (stage) {
    case LT_PACKET_STAGE_PRE:
        return "pre";
    case LT_PACKET_STAGE_POST:
        return "post";
    case LT_PACKET_STAGE_UNKNOWN:
    default:
        return "unknown";
    }
}

const char *lt_packet_direction_name(lt_packet_direction_t direction)
{
    switch (direction) {
    case LT_PACKET_DIR_IN:
        return "in";
    case LT_PACKET_DIR_OUT:
        return "out";
    case LT_PACKET_DIR_UNKNOWN:
    default:
        return "unknown";
    }
}

static void lt_packet_addr4(const unsigned char *p, char out[64])
{
    (void)snprintf(out, 64u, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
}

static void lt_packet_addr6(const unsigned char *p, char out[64])
{
    char tmp[INET6_ADDRSTRLEN];

    if (inet_ntop(AF_INET6, p, tmp, sizeof(tmp)) == NULL) {
        out[0] = '\0';
    } else {
        (void)snprintf(out, 64u, "%s", tmp);
    }
}

static int64_t lt_packet_now_ms(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

static bool lt_packet_ipv6_ext(uint8_t next)
{
    return next == 0u || next == 43u || next == 44u || next == 50u ||
           next == 51u || next == 60u || next == 135u;
}

static size_t lt_packet_skip_ipv6_ext(const unsigned char *bytes, size_t len,
                                      size_t offset, uint8_t *next)
{
    size_t current = offset + 40u;
    uint8_t header = *next;

    while (lt_packet_ipv6_ext(header) && current + 2u <= len) {
        size_t header_len;

        *next = bytes[current];
        if (header == 44u) {
            header_len = 8u;
        } else if (header == 50u) {
            break;
        } else {
            header_len = ((size_t)bytes[current + 1u] + 1u) * 8u;
        }
        if (header_len == 0u || current + header_len > len) {
            break;
        }
        current += header_len;
        header = *next;
    }
    return current;
}

static void lt_packet_parse_l4(const unsigned char *bytes, size_t len, lt_packet_info_t *info)
{
    size_t l4off = info->l4_offset;

    if (info->ip_proto == 6u && len >= l4off + 20u) {
        uint8_t data_offset = (uint8_t)((bytes[l4off + 12u] >> 4u) * 4u);

        info->l4 = LT_PACKET_L4_TCP;
        info->src_port = lt_packet_be16(bytes + l4off);
        info->dst_port = lt_packet_be16(bytes + l4off + 2u);
        info->tcp_flags = bytes[l4off + 13u];
        if (data_offset >= 20u && len >= l4off + data_offset) {
            info->payload_offset = l4off + data_offset;
            info->payload_len = len - info->payload_offset;
        } else {
            info->payload_offset = l4off + 20u;
            info->payload_len = len > info->payload_offset ? len - info->payload_offset : 0u;
        }
    } else if (info->ip_proto == 17u && len >= l4off + 8u) {
        info->l4 = LT_PACKET_L4_UDP;
        info->src_port = lt_packet_be16(bytes + l4off);
        info->dst_port = lt_packet_be16(bytes + l4off + 2u);
        info->payload_offset = l4off + 8u;
        info->payload_len = len - info->payload_offset;
    } else if (info->ip_proto == 1u && len >= l4off + 2u) {
        info->l4 = LT_PACKET_L4_ICMP;
        info->icmp_type = bytes[l4off];
        info->icmp_code = bytes[l4off + 1u];
        info->payload_offset = l4off + 4u;
        info->payload_len = len > info->payload_offset ? len - info->payload_offset : 0u;
    } else if (info->ip_proto == 58u && len >= l4off + 2u) {
        info->l4 = LT_PACKET_L4_ICMPV6;
        info->icmp_type = bytes[l4off];
        info->icmp_code = bytes[l4off + 1u];
        info->payload_offset = l4off + 4u;
        info->payload_len = len > info->payload_offset ? len - info->payload_offset : 0u;
    }
}

int lt_packet_classify_l3(const void *data, size_t len, lt_packet_info_t *out_info)
{
    const unsigned char *bytes = (const unsigned char *)data;

    if (data == NULL || out_info == NULL || len < 1u) {
        return -EINVAL;
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->l3 = LT_PACKET_L3_UNKNOWN;
    out_info->l4 = LT_PACKET_L4_UNKNOWN;
    out_info->hook = LT_PACKET_HOOK_UNKNOWN;
    out_info->stage = LT_PACKET_STAGE_UNKNOWN;
    out_info->direction = LT_PACKET_DIR_UNKNOWN;
    out_info->packet_len = len > 65535u ? 65535u : (uint16_t)len;
    out_info->captured_len = out_info->packet_len;
    out_info->time_ms = lt_packet_now_ms();
    if ((bytes[0] >> 4u) == 4u) {
        uint8_t ihl;
        size_t ip_len;
        size_t l4off;

        if (len < 20u) {
            return 0;
        }
        ihl = (uint8_t)((bytes[0] & 0x0fu) * 4u);
        if (ihl < 20u || len < ihl) {
            return 0;
        }
        out_info->l3 = LT_PACKET_L3_IPV4;
        out_info->ethertype = 0x0800u;
        out_info->l3_offset = 0u;
        out_info->ip_proto = bytes[9u];
        lt_packet_addr4(bytes + 12u, out_info->src);
        lt_packet_addr4(bytes + 16u, out_info->dst);
        ip_len = (size_t)lt_packet_be16(bytes + 2u);
        if (ip_len > 0u && ip_len < len) {
            out_info->packet_len = ip_len > 65535u ? 65535u : (uint16_t)ip_len;
        }
        l4off = ihl;
        out_info->l4_offset = l4off;
        lt_packet_parse_l4(bytes, len, out_info);
        return 0;
    }
    if ((bytes[0] >> 4u) == 6u) {
        size_t l4off;
        uint8_t next;

        if (len < 40u) {
            return 0;
        }
        out_info->l3 = LT_PACKET_L3_IPV6;
        out_info->ethertype = 0x86ddu;
        out_info->l3_offset = 0u;
        next = bytes[6u];
        lt_packet_addr6(bytes + 8u, out_info->src);
        lt_packet_addr6(bytes + 24u, out_info->dst);
        l4off = lt_packet_skip_ipv6_ext(bytes, len, 0u, &next);
        out_info->ip_proto = next;
        out_info->l4_offset = l4off;
        lt_packet_parse_l4(bytes, len, out_info);
    }
    return 0;
}

int lt_packet_classify(const void *data, size_t len, lt_packet_info_t *out_info)
{
    const unsigned char *bytes = (const unsigned char *)data;
    size_t offset = 14u;
    uint16_t ethertype;
    uint16_t outer_vlan = 0u;
    uint16_t inner_vlan = 0u;
    int rc;

    if (data == NULL || out_info == NULL || len < 14u) {
        return -EINVAL;
    }
    ethertype = lt_packet_be16(bytes + 12u);
    if ((ethertype == 0x8100u || ethertype == 0x88a8u) && len >= offset + 4u) {
        outer_vlan = (uint16_t)(lt_packet_be16(bytes + offset) & 0x0fffu);
        ethertype = lt_packet_be16(bytes + offset + 2u);
        offset += 4u;
        if ((ethertype == 0x8100u || ethertype == 0x88a8u) && len >= offset + 4u) {
            inner_vlan = (uint16_t)(lt_packet_be16(bytes + offset) & 0x0fffu);
            ethertype = lt_packet_be16(bytes + offset + 2u);
            offset += 4u;
        }
    }
    if (ethertype == 0x0806u) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->l3 = LT_PACKET_L3_ARP;
        out_info->l4 = LT_PACKET_L4_UNKNOWN;
        out_info->hook = LT_PACKET_HOOK_PACKET;
        out_info->stage = LT_PACKET_STAGE_UNKNOWN;
        out_info->direction = LT_PACKET_DIR_UNKNOWN;
        out_info->ethertype = ethertype;
        out_info->vlan_id = inner_vlan != 0u ? inner_vlan : outer_vlan;
        out_info->outer_vlan_id = outer_vlan;
        out_info->packet_len = len > 65535u ? 65535u : (uint16_t)len;
        out_info->captured_len = out_info->packet_len;
        out_info->l2_offset = 0u;
        out_info->l3_offset = offset;
        out_info->time_ms = lt_packet_now_ms();
        if (len >= offset + 28u) {
            lt_packet_addr4(bytes + offset + 14u, out_info->src);
            lt_packet_addr4(bytes + offset + 24u, out_info->dst);
        }
        return 0;
    }
    rc = lt_packet_classify_l3(bytes + offset, len - offset, out_info);
    if (rc == 0) {
        out_info->hook = LT_PACKET_HOOK_PACKET;
        out_info->ethertype = ethertype;
        out_info->vlan_id = inner_vlan != 0u ? inner_vlan : outer_vlan;
        out_info->outer_vlan_id = outer_vlan;
        out_info->captured_len = len > 65535u ? 65535u : (uint16_t)len;
        out_info->l2_offset = 0u;
        out_info->l3_offset += offset;
        if (out_info->l4_offset > 0u) {
            out_info->l4_offset += offset;
        }
        if (out_info->payload_offset > 0u) {
            out_info->payload_offset += offset;
        }
    }
    return rc;
}

void lt_packet_sample_init(lt_packet_sample_t *sample)
{
    if (sample != NULL) {
        memset(sample, 0, sizeof(*sample));
        sample->available = 1;
    }
}

static void lt_packet_top_add(lt_packet_top_t *items, size_t *count, size_t capacity,
                              const char *key, uint64_t bytes)
{
    size_t i;

    if (items == NULL || count == NULL || capacity == 0u || key == NULL || key[0] == '\0') {
        return;
    }
    for (i = 0u; i < *count; i++) {
        if (strcmp(items[i].key, key) == 0) {
            items[i].packets++;
            items[i].bytes += bytes;
            while (i > 0u && items[i].packets > items[i - 1u].packets) {
                lt_packet_top_t tmp = items[i - 1u];
                items[i - 1u] = items[i];
                items[i] = tmp;
                i--;
            }
            return;
        }
    }
    if (*count < capacity) {
        i = (*count)++;
        (void)snprintf(items[i].key, sizeof(items[i].key), "%s", key);
        items[i].packets = 1u;
        items[i].bytes = bytes;
        while (i > 0u && items[i].packets > items[i - 1u].packets) {
            lt_packet_top_t tmp = items[i - 1u];
            items[i - 1u] = items[i];
            items[i] = tmp;
            i--;
        }
    }
}

int lt_packet_sample_add(lt_packet_sample_t *sample, const lt_packet_info_t *info)
{
    char key[160];

    if (sample == NULL || info == NULL) {
        return -EINVAL;
    }
    sample->available = 1;
    sample->packets++;
    sample->bytes += info->packet_len;
    if ((size_t)info->l3 < sizeof(sample->l3_counts) / sizeof(sample->l3_counts[0])) {
        sample->l3_counts[info->l3]++;
    }
    if ((size_t)info->l4 < sizeof(sample->l4_counts) / sizeof(sample->l4_counts[0])) {
        sample->l4_counts[info->l4]++;
    }
    if (info->src[0] != '\0' && info->dst[0] != '\0') {
        (void)snprintf(key, sizeof(key), "%s -> %s", info->src, info->dst);
        lt_packet_top_add(sample->talkers, &sample->talker_count,
                          sizeof(sample->talkers) / sizeof(sample->talkers[0]),
                          key, info->packet_len);
    }
    if ((info->l4 == LT_PACKET_L4_TCP || info->l4 == LT_PACKET_L4_UDP) &&
        (info->src_port != 0u || info->dst_port != 0u)) {
        uint16_t port = info->dst_port != 0u ? info->dst_port : info->src_port;
        (void)snprintf(key, sizeof(key), "%s/%u", lt_packet_l4_name(info->l4), (unsigned)port);
        lt_packet_top_add(sample->ports, &sample->port_count,
                          sizeof(sample->ports) / sizeof(sample->ports[0]),
                          key, info->packet_len);
    }
    return 0;
}

#ifdef __linux__

int lt_packet_sampler_open(const char *iface, size_t snaplen, lt_packet_sampler_t **out_sampler)
{
    lt_packet_sampler_t *sampler;
    int fd;

    if (out_sampler == NULL) {
        return -EINVAL;
    }
    *out_sampler = NULL;
    if (snaplen == 0u) {
        snaplen = 128u;
    }
    if (snaplen > 2048u) {
        snaplen = 2048u;
    }
    fd = socket(AF_PACKET, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, htons(ETH_P_ALL));
    if (fd < 0) {
        return -errno;
    }
    if (iface != NULL && iface[0] != '\0') {
        struct sockaddr_ll addr;
        unsigned int ifindex = if_nametoindex(iface);
        if (ifindex == 0u) {
            int rc = -errno;
            if (rc == 0) {
                rc = -ENODEV;
            }
            close(fd);
            return rc;
        }
        memset(&addr, 0, sizeof(addr));
        addr.sll_family = AF_PACKET;
        addr.sll_ifindex = (int)ifindex;
        addr.sll_protocol = htons(ETH_P_ALL);
        if (bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0) {
            int rc = -errno;
            close(fd);
            return rc;
        }
    }
    sampler = (lt_packet_sampler_t *)calloc(1u, sizeof(*sampler));
    if (sampler == NULL) {
        close(fd);
        return -ENOMEM;
    }
    sampler->fd = fd;
    sampler->snaplen = snaplen;
    lt_packet_sample_init(&sampler->sample);
    *out_sampler = sampler;
    return 0;
}

void lt_packet_sampler_free(lt_packet_sampler_t *sampler)
{
    if (sampler == NULL) {
        return;
    }
    if (sampler->fd >= 0) {
        close(sampler->fd);
    }
    free(sampler);
}

void lt_packet_sampler_reset(lt_packet_sampler_t *sampler)
{
    if (sampler != NULL) {
        lt_packet_sample_init(&sampler->sample);
    }
}

int lt_packet_sampler_poll(lt_packet_sampler_t *sampler, uint32_t max_packets)
{
    return lt_packet_sampler_poll_cb(sampler, max_packets, NULL, NULL);
}

int lt_packet_sampler_poll_cb(lt_packet_sampler_t *sampler, uint32_t max_packets,
                              lt_packet_sample_cb callback, void *user_data)
{
    unsigned char frame[2048];
    uint32_t count = 0u;

    if (sampler == NULL) {
        return -EINVAL;
    }
    if (max_packets == 0u) {
        max_packets = 256u;
    }
    while (count < max_packets) {
        lt_packet_info_t info;
        ssize_t n = recv(sampler->fd, frame, sampler->snaplen, 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            if (errno == EINTR) {
                continue;
            }
            sampler->sample.available = 0;
            sampler->sample.error_code = errno;
            return -errno;
        }
        if (n == 0) {
            break;
        }
        if (lt_packet_classify(frame, (size_t)n, &info) == 0) {
            if (callback != NULL) {
                callback(&info, frame, (size_t)n, user_data);
            }
            (void)lt_packet_sample_add(&sampler->sample, &info);
        }
        count++;
    }
    return 0;
}

int lt_packet_sampler_snapshot(const lt_packet_sampler_t *sampler, lt_packet_sample_t *out_sample)
{
    if (sampler == NULL || out_sample == NULL) {
        return -EINVAL;
    }
    *out_sample = sampler->sample;
    return 0;
}

#else /* !__linux__ */

/* AF_PACKET sampling is Linux-only. Off Linux the sampler API reports
 * unavailable so netdashd/netaudit degrade to "packet sample unavailable"
 * rather than failing to build. The pure-logic classifiers above
 * (lt_packet_classify, lt_packet_sample_add, ...) remain cross-platform. */

int lt_packet_sampler_open(const char *iface, size_t snaplen, lt_packet_sampler_t **out_sampler)
{
    (void)iface;
    (void)snaplen;
    if (out_sampler == NULL) {
        return -EINVAL;
    }
    *out_sampler = NULL;
    return -ENOTSUP;
}

void lt_packet_sampler_free(lt_packet_sampler_t *sampler)
{
    (void)sampler;
}

void lt_packet_sampler_reset(lt_packet_sampler_t *sampler)
{
    (void)sampler;
}

int lt_packet_sampler_poll(lt_packet_sampler_t *sampler, uint32_t max_packets)
{
    (void)sampler;
    (void)max_packets;
    return -ENOTSUP;
}

int lt_packet_sampler_poll_cb(lt_packet_sampler_t *sampler, uint32_t max_packets,
                              lt_packet_sample_cb callback, void *user_data)
{
    (void)sampler;
    (void)max_packets;
    (void)callback;
    (void)user_data;
    return -ENOTSUP;
}

int lt_packet_sampler_snapshot(const lt_packet_sampler_t *sampler, lt_packet_sample_t *out_sample)
{
    (void)sampler;
    if (out_sample == NULL) {
        return -EINVAL;
    }
    lt_packet_sample_init(out_sample);
    return -ENOTSUP;
}

#endif /* __linux__ */
