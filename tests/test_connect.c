#include <tools/compat.h>
#include <tools/connect.h>

#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    int listen_fd;
    int accepted;
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    lt_connect_result_t result;
    int yes = 1;

    listen_fd = lt_socket_cloexec(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        CHECK(lt_connect_timed(NULL, 80u, 1000u, &result) == -22);
        return 0;
    }
    (void)setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    CHECK(listen(listen_fd, 4) == 0);
    CHECK(getsockname(listen_fd, (struct sockaddr *)&addr, &len) == 0);
    CHECK(lt_connect_timed("127.0.0.1", ntohs(addr.sin_port), 1000u, &result) == 0);
    CHECK(result.connected);
    accepted = lt_accept_cloexec(listen_fd, NULL, NULL);
    CHECK(accepted >= 0);
    close(accepted);
    close(listen_fd);
    CHECK(lt_connect_timed(NULL, 80u, 1000u, &result) == -22);
    return 0;
}
