#include <tools/connect.h>

#include <tools/compat.h>
#include <tools/time.h>

#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void lt_connect_addr_text(const struct sockaddr *addr, socklen_t len, char *out, size_t out_size)
{
    char host[NI_MAXHOST];
    char service[NI_MAXSERV];

    if (out == NULL || out_size == 0u) {
        return;
    }
    out[0] = '\0';
    if (getnameinfo(addr, len, host, sizeof(host), service, sizeof(service),
                    NI_NUMERICHOST | NI_NUMERICSERV) == 0) {
        (void)snprintf(out, out_size, "%s:%s", host, service);
    }
}

int lt_connect_timed(const char *host, uint16_t port, uint32_t timeout_ms,
                     lt_connect_result_t *out)
{
    struct addrinfo hints;
    struct addrinfo *results = NULL;
    struct addrinfo *it;
    char service[16];
    int64_t start;
    int64_t after_dns;
    int rc;

    if (host == NULL || host[0] == '\0' || port == 0u || out == NULL) {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    out->error_code = ETIMEDOUT;
    if (timeout_ms == 0u) {
        timeout_ms = 3000u;
    }
    start = lt_time_monotonic_ms();
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    (void)snprintf(service, sizeof(service), "%u", (unsigned)port);
    rc = getaddrinfo(host, service, &hints, &results);
    after_dns = lt_time_monotonic_ms();
    out->dns_ms = after_dns - start;
    if (rc != 0) {
        out->error_code = EADDRNOTAVAIL;
        out->total_ms = lt_time_monotonic_ms() - start;
        return -EADDRNOTAVAIL;
    }
    for (it = results; it != NULL; it = it->ai_next) {
        struct pollfd pfd;
        int fd;
        int err = 0;
        socklen_t err_len = sizeof(err);
        int64_t conn_start;
        int wait_ms;

        fd = lt_socket_nonblock(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (fd < 0) {
            continue;
        }
        out->family = it->ai_family;
        conn_start = lt_time_monotonic_ms();
        if (connect(fd, it->ai_addr, it->ai_addrlen) == 0) {
            out->connected = true;
        } else if (errno != EINPROGRESS) {
            out->error_code = errno;
            close(fd);
            continue;
        }
        if (!out->connected) {
            int64_t elapsed = lt_time_monotonic_ms() - start;
            if (elapsed >= (int64_t)timeout_ms) {
                close(fd);
                continue;
            }
            wait_ms = (int)((int64_t)timeout_ms - elapsed);
            pfd.fd = fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            rc = poll(&pfd, 1u, wait_ms);
            if (rc <= 0) {
                out->error_code = rc == 0 ? ETIMEDOUT : errno;
                close(fd);
                continue;
            }
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0 || err != 0) {
                out->error_code = err == 0 ? errno : err;
                close(fd);
                continue;
            }
            out->connected = true;
        }
        out->connect_ms = lt_time_monotonic_ms() - conn_start;
        out->total_ms = lt_time_monotonic_ms() - start;
        out->error_code = 0;
        {
            struct sockaddr_storage local;
            struct sockaddr_storage peer;
            socklen_t local_len = sizeof(local);
            socklen_t peer_len = sizeof(peer);
            if (getsockname(fd, (struct sockaddr *)&local, &local_len) == 0) {
                lt_connect_addr_text((struct sockaddr *)&local, local_len,
                                     out->local_addr, sizeof(out->local_addr));
            }
            if (getpeername(fd, (struct sockaddr *)&peer, &peer_len) == 0) {
                lt_connect_addr_text((struct sockaddr *)&peer, peer_len,
                                     out->peer_addr, sizeof(out->peer_addr));
            }
        }
        close(fd);
        freeaddrinfo(results);
        return 0;
    }
    freeaddrinfo(results);
    out->total_ms = lt_time_monotonic_ms() - start;
    return out->error_code == 0 ? -ECONNREFUSED : -out->error_code;
}
