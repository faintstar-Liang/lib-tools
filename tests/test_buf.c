#include <tools/buf.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    lt_buf_t *buf = NULL;

    CHECK(lt_buf_new(0u, &buf) == 0);
    CHECK(lt_buf_append_cstr(buf, "hello") == 0);
    CHECK(lt_buf_appendf(buf, " %d", 42) == 0);
    CHECK(strcmp(lt_buf_data(buf), "hello 42") == 0);
    CHECK(lt_buf_consume(buf, 6u) == 0);
    CHECK(strcmp(lt_buf_data(buf), "42") == 0);
    lt_buf_clear(buf);
    CHECK(lt_buf_size(buf) == 0u);
    lt_buf_free(buf);
    return 0;
}
