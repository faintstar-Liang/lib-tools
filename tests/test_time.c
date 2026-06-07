#include <tools/time.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    char text[40];
    int64_t mono = lt_time_monotonic_ms();
    int64_t wall = lt_time_wall_ms();

    CHECK(mono > 0);
    CHECK(wall > 0);
    CHECK(lt_time_format_iso8601_ms(0, text, sizeof(text)) == 0);
    CHECK(strcmp(text, "1970-01-01T00:00:00.000Z") == 0);
    return 0;
}
