#include <tools/tcp.h>

#include <tools/compat.h>
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int lt_tcp_set_nonblock(int fd, bool nonblock)
{
    int flags;

    if (fd < 0) {
        return -EINVAL;
    }
    flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return lt_errno_result();
    }
    if (nonblock) {
        flags |= O_NONBLOCK;
    } else {
        flags &= ~O_NONBLOCK;
    }
    if (fcntl(fd, F_SETFL, flags) != 0) {
        return lt_errno_result();
    }
    return 0;
}

int lt_tcp_set_cloexec(int fd)
{
    int flags;

    if (fd < 0) {
        return -EINVAL;
    }
    flags = fcntl(fd, F_GETFD, 0);
    if (flags < 0) {
        return lt_errno_result();
    }
    if (fcntl(fd, F_SETFD, flags | FD_CLOEXEC) != 0) {
        return lt_errno_result();
    }
    return 0;
}

int lt_tcp_listen(const char *host, uint16_t port, int backlog, int *out_fd)
{
    struct addrinfo hints;
    struct addrinfo *results = NULL;
    struct addrinfo *it;
    char service[16];
    int rc;
    int listen_fd = -1;

    if (out_fd == NULL || port == 0u) {
        return -EINVAL;
    }
    *out_fd = -1;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    (void)snprintf(service, sizeof(service), "%u", (unsigned)port);

    rc = getaddrinfo(host != NULL && host[0] != '\0' ? host : NULL, service, &hints, &results);
    if (rc != 0) {
        return -EADDRNOTAVAIL;
    }

    for (it = results; it != NULL; it = it->ai_next) {
        int yes = 1;

        listen_fd = lt_socket_nonblock(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (listen_fd < 0) {
            continue;
        }
        (void)setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        if (bind(listen_fd, it->ai_addr, it->ai_addrlen) == 0 &&
            listen(listen_fd, backlog > 0 ? backlog : 128) == 0) {
            break;
        }
        close(listen_fd);
        listen_fd = -1;
    }

    freeaddrinfo(results);
    if (listen_fd < 0) {
        return lt_errno_result();
    }
    *out_fd = listen_fd;
    return 0;
}

int lt_tcp_accept(int listen_fd, char *addr, size_t addr_size, uint16_t *port, int *out_fd)
{
    struct sockaddr_storage storage;
    socklen_t len = sizeof(storage);
    int fd;

    if (listen_fd < 0 || out_fd == NULL) {
        return -EINVAL;
    }
    *out_fd = -1;

    fd = lt_accept_nonblock(listen_fd, (struct sockaddr *)&storage, &len);
    if (fd < 0) {
        return lt_errno_result();
    }

    if (addr != NULL && addr_size > 0u) {
        char host[NI_MAXHOST];
        char service[NI_MAXSERV];
        if (getnameinfo((struct sockaddr *)&storage, len, host, sizeof(host), service, sizeof(service),
                        NI_NUMERICHOST | NI_NUMERICSERV) == 0) {
            (void)snprintf(addr, addr_size, "%s", host);
            if (port != NULL) {
                *port = (uint16_t)strtoul(service, NULL, 10);
            }
        } else {
            addr[0] = '\0';
        }
    }

    *out_fd = fd;
    return 0;
}

int lt_tcp_connect(const char *host, uint16_t port, bool nonblock, int *out_fd)
{
    struct addrinfo hints;
    struct addrinfo *results = NULL;
    struct addrinfo *it;
    char service[16];
    int rc;
    int fd = -1;

    if (host == NULL || host[0] == '\0' || port == 0u || out_fd == NULL) {
        return -EINVAL;
    }
    *out_fd = -1;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    (void)snprintf(service, sizeof(service), "%u", (unsigned)port);
    rc = getaddrinfo(host, service, &hints, &results);
    if (rc != 0) {
        return -EADDRNOTAVAIL;
    }
    for (it = results; it != NULL; it = it->ai_next) {
        if (nonblock) {
            fd = lt_socket_nonblock(it->ai_family, it->ai_socktype, it->ai_protocol);
        } else {
            fd = lt_socket_cloexec(it->ai_family, it->ai_socktype, it->ai_protocol);
        }
        if (fd < 0) {
            continue;
        }
        if (connect(fd, it->ai_addr, it->ai_addrlen) == 0) {
            break;
        }
        if (nonblock && errno == EINPROGRESS) {
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(results);
    if (fd < 0) {
        return lt_errno_result();
    }
    *out_fd = fd;
    return 0;
}

int lt_tcp_peer_name(int fd, char *addr, size_t addr_size, uint16_t *port)
{
    struct sockaddr_storage storage;
    socklen_t len = sizeof(storage);
    char host[NI_MAXHOST];
    char service[NI_MAXSERV];

    if (fd < 0) {
        return -EINVAL;
    }
    if (getpeername(fd, (struct sockaddr *)&storage, &len) != 0) {
        return lt_errno_result();
    }
    if (getnameinfo((struct sockaddr *)&storage, len, host, sizeof(host), service, sizeof(service),
                    NI_NUMERICHOST | NI_NUMERICSERV) != 0) {
        return -EINVAL;
    }
    if (addr != NULL && addr_size > 0u) {
        (void)snprintf(addr, addr_size, "%s", host);
    }
    if (port != NULL) {
        *port = (uint16_t)strtoul(service, NULL, 10);
    }
    return 0;
}
