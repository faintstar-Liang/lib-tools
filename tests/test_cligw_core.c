#include "cg_core.h"

#include <tools/buf.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    cg_manager_t manager;
    cg_session_t *session = NULL;
    cg_expect_result_t result;
    lt_buf_t *json = NULL;
    uint64_t mark;
    uint64_t seq = 0u;

    cg_manager_init(&manager, "off");
    CHECK(cg_token_ok(&manager, NULL));
    CHECK(cg_manager_add_profile_spec(&manager, "router=127.0.0.1:23", "# $") == 0);
    CHECK(cg_profile_find(&manager, "router") != NULL);
    CHECK(cg_session_create(&manager, "router", "dut1", &session) == 0);
    CHECK(session != NULL);
    CHECK(cg_session_create(&manager, "router", "dut1", &session) == 0);
    CHECK(strcmp(session->name, "dut1") == 0);
    mark = cg_session_history_mark(session);
    CHECK(cg_session_append_output(session, "login: ", 7u, &seq) == 0);
    CHECK(seq == 1u);
    CHECK(cg_session_expect_regex(session, "login: $", mark, &result) == 0);
    CHECK(result.matched);
    CHECK(strcmp(result.match, "login: ") == 0);
    mark = cg_session_history_mark(session);
    CHECK(cg_session_expect_regex(session, "never", mark, &result) == -2);
    CHECK(cg_session_append_output(session, "show version\r\nOK\r\n# ", 20u, &seq) == 0);
    CHECK(cg_session_expect_regex(session, "OK\r\n# $", mark, &result) == 0);
    CHECK(strstr(result.before, "show version") != NULL);
    CHECK(lt_buf_new(4096u, &json) == 0);
    CHECK(cg_manager_profiles_json(&manager, json) == 0);
    CHECK(strstr(lt_buf_data(json), "router") != NULL);
    lt_buf_clear(json);
    CHECK(cg_manager_sessions_json(&manager, json) == 0);
    CHECK(strstr(lt_buf_data(json), "dut1") != NULL);
    lt_buf_clear(json);
    CHECK(cg_session_append_json(session, true, json) == 0);
    CHECK(strstr(lt_buf_data(json), "history_b64") != NULL);
    lt_buf_clear(json);
    CHECK(cg_output_event_json(session, "x", 1u, 99u, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"output\"") != NULL);
    lt_buf_free(json);
    cg_manager_close(&manager);

    cg_manager_init(&manager, "tok");
    CHECK(!cg_token_ok(&manager, NULL));
    CHECK(cg_token_ok(&manager, "tok"));
    cg_manager_close(&manager);
    return 0;
}
