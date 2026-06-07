#include <tools/tcp.h>

#include <fcntl.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    int fds[2];
    int flags;

    CHECK(pipe(fds) == 0);
    CHECK(lt_tcp_set_nonblock(fds[0], true) == 0);
    flags = fcntl(fds[0], F_GETFL, 0);
    CHECK((flags & O_NONBLOCK) != 0);
    CHECK(lt_tcp_set_cloexec(fds[0]) == 0);
    flags = fcntl(fds[0], F_GETFD, 0);
    CHECK((flags & FD_CLOEXEC) != 0);
    close(fds[0]);
    close(fds[1]);
    return 0;
}
