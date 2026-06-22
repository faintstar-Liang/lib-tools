#include <tools/icmp.h>

#include <tools/compat.h>
#include <tools/time.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/icmp6.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifdef __linux__
#include <netinet/ip.h>
#include <netinet/ip_icmp.h>
#endif
#include <unistd.h>

uint16_t lt_icmp_checksum(const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    uint32_t sum = 0u;

    while (len >= 2u) {
        sum += (uint16_t)(((uint16_t)p[0] << 8u) | p[1]);
        p += 2;
        len -= 2u;
    }
    if (len != 0u) {
        sum += (uint16_t)((uint16_t)p[0] << 8u);
    }
    while ((sum >> 16u) != 0u) {
        sum = (sum & 0xffffu) + (sum >> 16u);
    }
    return (uint16_t)~sum;
}

#ifdef __linux__

static void lt_icmp_addr_text(const struct sockaddr *addr, socklen_t len, char *out, size_t out_size)
{
    if (out == NULL || out_size == 0u) {
        return;
    }
    out[0] = '\0';
    (void)getnameinfo(addr, len, out, (socklen_t)out_size, NULL, 0, NI_NUMERICHOST);
}

static int lt_icmp_resolve(const char *target, int family, struct sockaddr_storage *addr, socklen_t *addr_len)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    int rc;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = family == 0 ? AF_UNSPEC : family;
    hints.ai_socktype = SOCK_RAW;
    rc = getaddrinfo(target, NULL, &hints, &res);
    if (rc != 0 || res == NULL) {
        return -EADDRNOTAVAIL;
    }
    if (res->ai_family != AF_INET && res->ai_family != AF_INET6) {
        freeaddrinfo(res);
        return -EAFNOSUPPORT;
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

int lt_icmp_echo_once(const char *target, int family, uint16_t ident, uint16_t seq,
                      size_t payload_size, uint32_t timeout_ms, lt_icmp_result_t *out)
{
    struct sockaddr_storage addr;
    socklen_t addr_len = 0;
    int proto;
    int fd;
    unsigned char packet[sizeof(struct icmp6_hdr) + 256u];
    size_t packet_len;
    int64_t start;
    struct pollfd pfd;
    int rc;

    if (target == NULL || target[0] == '\0' || out == NULL || payload_size > 256u) {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    rc = lt_icmp_resolve(target, family, &addr, &addr_len);
    if (rc != 0) {
        out->error_code = -rc;
        return rc;
    }
    out->family = addr.ss_family;
    proto = addr.ss_family == AF_INET ? IPPROTO_ICMP : IPPROTO_ICMPV6;
    fd = lt_socket_cloexec(addr.ss_family, SOCK_RAW, proto);
    if (fd < 0) {
        out->available = false;
        out->error_code = errno;
        if (errno == EPERM || errno == EACCES) {
            return -EACCES;
        }
        return -errno;
    }
    out->available = true;
    memset(packet, 0xa5, sizeof(packet));
    if (addr.ss_family == AF_INET) {
        struct icmphdr *icmp = (struct icmphdr *)packet;
        packet_len = sizeof(*icmp) + payload_size;
        memset(icmp, 0, sizeof(*icmp));
        icmp->type = ICMP_ECHO;
        icmp->code = 0;
        icmp->un.echo.id = htons(ident);
        icmp->un.echo.sequence = htons(seq);
        icmp->checksum = lt_icmp_checksum(packet, packet_len);
    } else {
        struct icmp6_hdr *icmp6 = (struct icmp6_hdr *)packet;
        packet_len = sizeof(*icmp6) + payload_size;
        memset(icmp6, 0, sizeof(*icmp6));
        icmp6->icmp6_type = ICMP6_ECHO_REQUEST;
        icmp6->icmp6_code = 0;
        icmp6->icmp6_id = htons(ident);
        icmp6->icmp6_seq = htons(seq);
    }
    start = lt_time_monotonic_ms();
    if (sendto(fd, packet, packet_len, 0, (struct sockaddr *)&addr, addr_len) < 0) {
        rc = -errno;
        out->error_code = errno;
        close(fd);
        return rc;
    }
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    rc = poll(&pfd, 1u, (int)(timeout_ms == 0u ? 3000u : timeout_ms));
    if (rc <= 0) {
        out->error_code = rc == 0 ? ETIMEDOUT : errno;
        close(fd);
        return rc == 0 ? -ETIMEDOUT : -errno;
    }
    for (;;) {
        unsigned char reply[1500];
        struct sockaddr_storage peer;
        socklen_t peer_len = sizeof(peer);
        ssize_t n = recvfrom(fd, reply, sizeof(reply), 0, (struct sockaddr *)&peer, &peer_len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            out->error_code = errno;
            close(fd);
            return -errno;
        }
        if (addr.ss_family == AF_INET) {
            size_t ip_hl;
            const struct icmphdr *icmp;
            if ((size_t)n < sizeof(struct iphdr) + sizeof(struct icmphdr)) {
                break;
            }
            ip_hl = (size_t)(reply[0] & 0x0fu) * 4u;
            if (ip_hl + sizeof(*icmp) > (size_t)n) {
                break;
            }
            icmp = (const struct icmphdr *)(reply + ip_hl);
            if (icmp->type == ICMP_ECHOREPLY &&
                ntohs(icmp->un.echo.id) == ident &&
                ntohs(icmp->un.echo.sequence) == seq) {
                out->received = true;
            }
        } else {
            const struct icmp6_hdr *icmp6 = (const struct icmp6_hdr *)reply;
            if ((size_t)n >= sizeof(*icmp6) &&
                icmp6->icmp6_type == ICMP6_ECHO_REPLY &&
                ntohs(icmp6->icmp6_id) == ident &&
                ntohs(icmp6->icmp6_seq) == seq) {
                out->received = true;
            }
        }
        if (out->received) {
            out->rtt_ms = lt_time_monotonic_ms() - start;
            lt_icmp_addr_text((struct sockaddr *)&peer, peer_len, out->responder, sizeof(out->responder));
            out->error_code = 0;
            close(fd);
            return 0;
        }
        break;
    }
    close(fd);
    out->error_code = ETIMEDOUT;
    return -ETIMEDOUT;
}

#else /* !__linux__ */

/* RAW ICMP echo is Linux-only: it depends on Linux-specific header layouts
 * (struct icmphdr / struct iphdr) and raw socket privileges that differ on
 * BSD/macOS. Off Linux the call reports unavailable so callers can fall back
 * to TCP-based connectivity probes (netprobe's --method tcp). */

int lt_icmp_echo_once(const char *target, int family, uint16_t ident, uint16_t seq,
                      size_t payload_size, uint32_t timeout_ms, lt_icmp_result_t *out)
{
    (void)family;
    (void)ident;
    (void)seq;
    (void)timeout_ms;
    /* mirror the Linux path's input validation so callers get consistent
     * -EINVAL for bad arguments regardless of platform; only well-formed
     * requests report the platform unavailable. */
    if (target == NULL || target[0] == '\0' || out == NULL || payload_size > 256u) {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    out->available = false;
    out->error_code = ENOTSUP;
    return -ENOTSUP;
}

#endif /* __linux__ */
