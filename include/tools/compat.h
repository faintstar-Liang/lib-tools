#ifndef LT_COMPAT_H
#define LT_COMPAT_H

/*
 * lt_compat: small platform-abstraction helpers used across the libtools
 * source tree. The library targets embedded Linux first, but compiles and
 * runs on macOS/BSD so the daemon-style apps (ntfyd, musicroomd, filexfer,
 * cligw, serialtool, smscodec, the room daemons) can be developed and tested
 * on a workstation.
 *
 * Two platform tiers:
 *   - socket/event helpers (this header): portable across Linux/macOS/BSD.
 *   - Linux kernel collectors (host/net/proc/packet/nflog/nft): compile on
 *     every platform but return -ENOTSUP off Linux so apps degrade gracefully.
 *
 * Everything here is an inline helper (header-only) to avoid adding a new
 * translation unit and to keep the call sites readable.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/socket.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- socket creation flags ------------------------------------------- */

#if defined(__linux__) || (defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK))
#define LT_HAVE_SOCK_FLAGS 1
#else
#define LT_HAVE_SOCK_FLAGS 0
#endif

/* Create a socket with FD_CLOEXEC set. On Linux with SOCK_CLOEXEC this is
 * atomic; otherwise we fall back to socket() + fcntl(F_SETFD, FD_CLOEXEC). */
static inline int lt_socket_cloexec(int domain, int type, int protocol)
{
    int fd;

#if LT_HAVE_SOCK_FLAGS
    fd = socket(domain, type | SOCK_CLOEXEC, protocol);
    if (fd >= 0) {
        return fd;
    }
    /* fall through to the portable path on EINVAL/EPROTONOSUPPORT */
    if (errno != EINVAL && errno != EPROTONOSUPPORT) {
        return fd;
    }
#endif
    fd = socket(domain, type, protocol);
    if (fd < 0) {
        return fd;
    }
    {
        int flags = fcntl(fd, F_GETFD);
        if (flags < 0 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) != 0) {
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
    }
    return fd;
}

/* Create a socket with FD_CLOEXEC and O_NONBLOCK both set. */
static inline int lt_socket_nonblock(int domain, int type, int protocol)
{
    int fd;

#if LT_HAVE_SOCK_FLAGS
    fd = socket(domain, type | SOCK_CLOEXEC | SOCK_NONBLOCK, protocol);
    if (fd >= 0) {
        return fd;
    }
    if (errno != EINVAL && errno != EPROTONOSUPPORT) {
        return fd;
    }
#endif
    fd = socket(domain, type, protocol);
    if (fd < 0) {
        return fd;
    }
    {
        int fflags = fcntl(fd, F_GETFL);
        int fdflags = fcntl(fd, F_GETFD);
        if (fflags < 0 || fdflags < 0 ||
            fcntl(fd, F_SETFL, fflags | O_NONBLOCK) != 0 ||
            fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC) != 0) {
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
    }
    return fd;
}

/* accept() with FD_CLOEXEC and O_NONBLOCK both set on the returned fd. */
static inline int lt_accept_nonblock(int listen_fd, struct sockaddr *addr,
                                     socklen_t *addrlen)
{
#if defined(__linux__) && defined(SOCK_NONBLOCK) && defined(SOCK_CLOEXEC)
    int fd = accept4(listen_fd, addr, addrlen, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (fd >= 0) {
        return fd;
    }
    if (errno != ENOSYS && errno != EINVAL) {
        return fd;
    }
#endif
    {
        int fd = accept(listen_fd, addr, addrlen);
        if (fd < 0) {
            return fd;
        }
        int fflags = fcntl(fd, F_GETFL);
        int fdflags = fcntl(fd, F_GETFD);
        if (fflags < 0 || fdflags < 0 ||
            fcntl(fd, F_SETFL, fflags | O_NONBLOCK) != 0 ||
            fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC) != 0) {
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
        return fd;
    }
}

/* accept() with only FD_CLOEXEC (caller will manage blocking itself). */
static inline int lt_accept_cloexec(int listen_fd, struct sockaddr *addr,
                                    socklen_t *addrlen)
{
#if defined(__linux__) && defined(SOCK_CLOEXEC)
    int fd = accept4(listen_fd, addr, addrlen, SOCK_CLOEXEC);
    if (fd >= 0) {
        return fd;
    }
    if (errno != ENOSYS && errno != EINVAL) {
        return fd;
    }
#endif
    {
        int fd = accept(listen_fd, addr, addrlen);
        if (fd < 0) {
            return fd;
        }
        int flags = fcntl(fd, F_GETFD);
        if (flags < 0 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) != 0) {
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
        return fd;
    }
}

/* Set FD_CLOEXEC on an already-created fd. Returns 0 or -1 with errno set. */
static inline int lt_fd_set_cloexec(int fd)
{
    int flags = fcntl(fd, F_GETFD);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

/* Set O_NONBLOCK on an already-created fd. Returns 0 or -1 with errno set. */
static inline int lt_fd_set_nonblock(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

#ifdef __cplusplus
}
#endif

#endif
