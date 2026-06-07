#include <tools/json.h>

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    lt_buf_t *buf = NULL;
    char text[64];
    int64_t count = 0;
    bool ok = false;

    CHECK(lt_buf_new(0u, &buf) == 0);
    CHECK(lt_buf_append_cstr(buf, "{") == 0);
    CHECK(lt_json_append_key_string(buf, "name", "a\"b", false) == 0);
    CHECK(lt_json_append_key_int(buf, "count", 7, true) == 0);
    CHECK(lt_json_append_key_bool(buf, "ok", true, true) == 0);
    CHECK(lt_buf_append_cstr(buf, "}") == 0);
    CHECK(strstr(lt_buf_data(buf), "a\\\"b") != NULL);
    CHECK(lt_json_get_string(lt_buf_data(buf), "name", text, sizeof(text)) == 0);
    CHECK(strcmp(text, "a\"b") == 0);
    CHECK(lt_json_get_int64(lt_buf_data(buf), "count", &count) == 0);
    CHECK(count == 7);
    CHECK(lt_json_get_bool(lt_buf_data(buf), "ok", &ok) == 0);
    CHECK(ok);
    lt_buf_free(buf);
    return 0;
}
