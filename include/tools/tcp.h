#ifndef LT_TCP_H
#define LT_TCP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API int lt_tcp_set_nonblock(int fd, bool nonblock);
LT_API int lt_tcp_set_cloexec(int fd);
LT_API int lt_tcp_listen(const char *host, uint16_t port, int backlog, int *out_fd);
LT_API int lt_tcp_accept(int listen_fd, char *addr, size_t addr_size, uint16_t *port, int *out_fd);
LT_API int lt_tcp_connect(const char *host, uint16_t port, bool nonblock, int *out_fd);
LT_API int lt_tcp_peer_name(int fd, char *addr, size_t addr_size, uint16_t *port);

#ifdef __cplusplus
}
#endif

#endif
