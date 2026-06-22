#include <tools/compat.h>
#include <tools/http_client.h>

#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    lt_http_url_t url;
    lt_http_client_result_t result;
    int listen_fd;
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    pid_t child;
    pid_t fetch_child;
    pid_t post_child;
    char request_url[128];
    lt_buf_t *body = NULL;

    CHECK(lt_http_client_parse_url("http://example.com:8080/a?b=c", &url) == 0);
    CHECK(url.port == 8080u);
    CHECK(lt_http_client_parse_url("ftp://example.com/", &url) == -EAFNOSUPPORT);
#ifndef NETPROBE_ENABLE_OPENSSL
    CHECK(lt_http_client_request("GET", "https://example.com/", 10u, 128u, &result) == -ENOTSUP);
#endif

    listen_fd = lt_socket_cloexec(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        return 0;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    CHECK(listen(listen_fd, 4) == 0);
    CHECK(getsockname(listen_fd, (struct sockaddr *)&addr, &len) == 0);
    child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        int fd = lt_accept_cloexec(listen_fd, NULL, NULL);
        const char reply[] = "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        char buf[512];
        if (fd >= 0) {
            (void)read(fd, buf, sizeof(buf));
            (void)write(fd, reply, sizeof(reply) - 1u);
            shutdown(fd, SHUT_WR);
            close(fd);
        }
        close(listen_fd);
        _exit(0);
    }
    (void)snprintf(request_url, sizeof(request_url), "http://127.0.0.1:%u/", (unsigned)ntohs(addr.sin_port));
    CHECK(lt_http_client_request("GET", request_url, 3000u, 1024u, &result) == 0);
    CHECK(result.status == 204);
    CHECK(result.bytes_read > 0u);
    close(listen_fd);
    CHECK(waitpid(child, NULL, 0) == child);

    listen_fd = lt_socket_cloexec(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        return 0;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    CHECK(listen(listen_fd, 4) == 0);
    len = sizeof(addr);
    CHECK(getsockname(listen_fd, (struct sockaddr *)&addr, &len) == 0);
    fetch_child = fork();
    CHECK(fetch_child >= 0);
    if (fetch_child == 0) {
        int fd = lt_accept_cloexec(listen_fd, NULL, NULL);
        const char reply[] = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello";
        char buf[512];
        if (fd >= 0) {
            (void)read(fd, buf, sizeof(buf));
            (void)write(fd, reply, sizeof(reply) - 1u);
            shutdown(fd, SHUT_WR);
            close(fd);
        }
        close(listen_fd);
        _exit(0);
    }
    (void)snprintf(request_url, sizeof(request_url), "http://127.0.0.1:%u/list.txt", (unsigned)ntohs(addr.sin_port));
    CHECK(lt_buf_new(16u, &body) == 0);
    CHECK(lt_http_client_fetch(request_url, 3000u, 1024u, body, &result) == 0);
    CHECK(result.status == 200);
    CHECK(strcmp(lt_buf_data(body), "hello") == 0);
    lt_buf_free(body);
    close(listen_fd);
    CHECK(waitpid(fetch_child, NULL, 0) == fetch_child);

    /* POST with body: the mock server echoes the request body back so we can
     * verify the body actually crossed the wire and Content-Length was set. */
    listen_fd = lt_socket_cloexec(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        return 0;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    CHECK(listen(listen_fd, 4) == 0);
    len = sizeof(addr);
    CHECK(getsockname(listen_fd, (struct sockaddr *)&addr, &len) == 0);
    post_child = fork();
    CHECK(post_child >= 0);
    if (post_child == 0) {
        int fd = lt_accept_cloexec(listen_fd, NULL, NULL);
        char rbuf[1024];
        ssize_t rn;
        const char *cl;
        unsigned long clen = 0u;
        char response[256];
        size_t total_seen = 0u;
        size_t header_end = 0u;
        size_t i;
        int have_header = 0;

        if (fd < 0) {
            close(listen_fd);
            _exit(0);
        }
        rn = read(fd, rbuf, sizeof(rbuf) - 1u);
        if (rn <= 0) {
            close(fd);
            close(listen_fd);
            _exit(0);
        }
        rbuf[rn] = '\0';
        /* find header terminator */
        for (i = 0u; i + 3u < (size_t)rn; i++) {
            if (rbuf[i] == '\r' && rbuf[i + 1u] == '\n' && rbuf[i + 2u] == '\r' && rbuf[i + 3u] == '\n') {
                header_end = i + 4u;
                have_header = 1;
                break;
            }
        }
        total_seen = (size_t)rn - header_end;
        cl = strstr(rbuf, "Content-Length:");
        if (cl != NULL) {
            clen = strtoul(cl + 15u, NULL, 10);
        }
        /* keep reading until we have the full body per Content-Length */
        while (have_header && total_seen < clen) {
            ssize_t m = read(fd, rbuf + rn, sizeof(rbuf) - 1u - (size_t)rn);
            if (m <= 0) {
                break;
            }
            rn += m;
            total_seen = (size_t)rn - header_end;
            if ((size_t)rn >= sizeof(rbuf) - 1u) {
                break;
            }
        }
        (void)snprintf(response, sizeof(response),
                       "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                       total_seen);
        (void)write(fd, response, strlen(response));
        if (have_header) {
            (void)write(fd, rbuf + header_end, total_seen);
        }
        shutdown(fd, SHUT_WR);
        close(fd);
        close(listen_fd);
        _exit(0);
    }
    (void)snprintf(request_url, sizeof(request_url), "http://127.0.0.1:%u/echo", (unsigned)ntohs(addr.sin_port));
    CHECK(lt_buf_new(16u, &body) == 0);
    CHECK(lt_http_client_post(request_url, "ping-body", 9u, "text/plain", 3000u, body, &result) == 0);
    CHECK(result.status == 200);
    CHECK(strcmp(lt_buf_data(body), "ping-body") == 0);
    lt_buf_free(body);
    close(listen_fd);
    CHECK(waitpid(post_child, NULL, 0) == post_child);

    /* request_with_body backward compat: NULL body behaves like old request() */
    listen_fd = lt_socket_cloexec(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        return 0;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    CHECK(listen(listen_fd, 4) == 0);
    len = sizeof(addr);
    CHECK(getsockname(listen_fd, (struct sockaddr *)&addr, &len) == 0);
    {
        pid_t nb_child = fork();
        CHECK(nb_child >= 0);
        if (nb_child == 0) {
            int fd = lt_accept_cloexec(listen_fd, NULL, NULL);
            const char reply[] = "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            char buf[512];
            if (fd >= 0) {
                (void)read(fd, buf, sizeof(buf));
                (void)write(fd, reply, sizeof(reply) - 1u);
                shutdown(fd, SHUT_WR);
                close(fd);
            }
            close(listen_fd);
            _exit(0);
        }
        (void)snprintf(request_url, sizeof(request_url), "http://127.0.0.1:%u/nb", (unsigned)ntohs(addr.sin_port));
        CHECK(lt_http_client_request_with_body("GET", request_url, NULL, 0u, NULL,
                                               3000u, 1024u, NULL, &result) == 0);
        CHECK(result.status == 204);
        close(listen_fd);
        CHECK(waitpid(nb_child, NULL, 0) == nb_child);
    }

    return 0;
}
