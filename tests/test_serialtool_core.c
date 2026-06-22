#include "serial_core.h"

#include <tools/base64.h>
#include <tools/buf.h>

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifdef __linux__
#include <pty.h>
#endif

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

static int test_core(void)
{
    st_manager_t manager;
    st_session_t *session = NULL;
    lt_serial_config_t config;
    const st_record_t *record = NULL;
    lt_buf_t *json = NULL;
    char decoded[160];
    unsigned char modbus[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x0a, 0xc5, 0xcd};

    st_manager_init(&manager);
    lt_serial_config_default(&config);
    CHECK(st_path_allowed(&manager, "/dev/ttyUSB0"));
    CHECK(!st_path_allowed(&manager, "../ttyUSB0"));
    CHECK(st_manager_add_macro_hex(&manager, "wake", "01 02 0a") == 0);
    CHECK(st_manager_find_macro(&manager, "wake") != NULL);
    CHECK(st_manager_add_profile(&manager, "temporary", &config, NULL) == 0);
    CHECK(st_manager_delete_profile(&manager, "temporary") == 0);
    CHECK(st_manager_delete_profile(&manager, "temporary") == -2);
    CHECK(st_session_create(&manager, "/dev/ttyUSB0", "unit", &config, &session) == 0);
    CHECK(session != NULL);
    CHECK(strlen(session->token) == ST_TOKEN_LEN - 1u);
    CHECK(st_session_record(session, ST_RECORD_RX, "AT\r\n", 4u, &record) == 0);
    CHECK(record != NULL);
    CHECK(strstr(record->decoded, "AT") != NULL);
    CHECK(st_decode_frame(modbus, sizeof(modbus), decoded, sizeof(decoded)) == 0);
    CHECK(strstr(decoded, "Modbus RTU") != NULL);
    CHECK(lt_buf_new(1024u, &json) == 0);
    CHECK(st_session_append_json(session, true, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"history\"") != NULL);
    lt_buf_clear(json);
    CHECK(st_manager_sessions_json(&manager, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"sessions\"") != NULL);
    lt_buf_free(json);
    st_manager_close(&manager);
    return 0;
}

#ifdef __linux__
static int test_openpty_session(void)
{
    int master = -1;
    int slave = -1;
    char name[LT_SERIAL_PATH_MAX];
    st_manager_t manager;
    st_session_t *session = NULL;
    lt_serial_config_t config;
    char buf[8];

    CHECK(openpty(&master, &slave, name, NULL, NULL) == 0);
    close(slave);
    st_manager_init(&manager);
    lt_serial_config_default(&config);
    config.exclusive = false;
    CHECK(st_session_create(&manager, name, "pty", &config, &session) == 0);
    CHECK(st_session_open(&manager, session) == 0);
    CHECK(session->state == ST_SESSION_OPEN);
    CHECK(write(lt_serial_fd(session->serial), "ok", 2u) == 2);
    CHECK(read(master, buf, sizeof(buf)) == 2);
    CHECK(memcmp(buf, "ok", 2u) == 0);
    st_manager_close(&manager);
    close(master);
    return 0;
}
#endif

int main(void)
{
    CHECK(test_core() == 0);
#ifdef __linux__
    CHECK(test_openpty_session() == 0);
#endif
    return 0;
}
