#include "np_core.h"

#include <tools/compat.h>
#include <tools/buf.h>

#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    np_core_t core;
    lt_probe_result_t result;
    lt_buf_t *json = NULL;
    int listen_fd;
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    char target[64];

    CHECK(np_core_init(&core, NULL) == 0);
    CHECK(lt_buf_new(65536u, &json) == 0);
    CHECK(np_core_health_json(&core, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"name\":\"netprobe\"") != NULL);
    lt_buf_clear(json);
    CHECK(np_core_capabilities_json(json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"scan\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"whois\"") != NULL);

    listen_fd = lt_socket_cloexec(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        CHECK(np_core_run_probe(&core, "pmtu", "127.0.0.1", "{}", &result) == 0);
        CHECK(strcmp(result.status, "unavailable") == 0);
        lt_buf_clear(json);
        CHECK(np_core_history_json(&core, json) == 0);
        CHECK(strstr(lt_buf_data(json), "\"probes\"") != NULL);
        lt_buf_free(json);
        np_core_free(&core);
        return 0;
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    CHECK(listen(listen_fd, 4) == 0);
    CHECK(getsockname(listen_fd, (struct sockaddr *)&addr, &len) == 0);
    (void)snprintf(target, sizeof(target), "127.0.0.1:%u", (unsigned)ntohs(addr.sin_port));
    CHECK(np_core_run_probe(&core, "tcp", target, "{\"count\":1,\"timeout_ms\":1000}", &result) == 0);
    CHECK(strcmp(result.status, "done") == 0);
    CHECK(strstr(result.result_json, "\"connected\":true") != NULL);
    close(listen_fd);

    CHECK(np_core_run_probe(&core, "pmtu", "127.0.0.1", "{}", &result) == 0);
    CHECK(strcmp(result.status, "unavailable") == 0);
    lt_buf_clear(json);
    CHECK(np_core_history_json(&core, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"probes\"") != NULL);

    lt_buf_free(json);
    np_core_free(&core);
    return 0;
}
