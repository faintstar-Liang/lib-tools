#include <tools/http_client.h>

#include <arpa/inet.h>
#include <stdio.h>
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
    char request_url[128];
    lt_buf_t *body = NULL;

    CHECK(lt_http_client_parse_url("http://example.com:8080/a?b=c", &url) == 0);
    CHECK(url.port == 8080u);
    CHECK(lt_http_client_parse_url("ftp://example.com/", &url) == -97);
#ifndef NETPROBE_ENABLE_OPENSSL
    CHECK(lt_http_client_request("GET", "https://example.com/", 10u, 128u, &result) == -95);
#endif

    listen_fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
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
        int fd = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);
        const char reply[] = "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        char buf[512];
        if (fd >= 0) {
            (void)read(fd, buf, sizeof(buf));
            (void)write(fd, reply, sizeof(reply) - 1u);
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

    listen_fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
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
        int fd = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);
        const char reply[] = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello";
        char buf[512];
        if (fd >= 0) {
            (void)read(fd, buf, sizeof(buf));
            (void)write(fd, reply, sizeof(reply) - 1u);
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
    return 0;
}
