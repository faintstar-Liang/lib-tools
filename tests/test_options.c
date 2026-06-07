#include <tools/options.h>

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    bool foreground = false;
    int interval = 0;
    const char *config = NULL;
    int index = 0;
    char *argv[] = {
        (char *)"prog",
        (char *)"--foreground",
        (char *)"-i",
        (char *)"300",
        (char *)"--config=demo.conf",
        (char *)"positional",
    };
    lt_option_t options[] = {
        {"foreground", 'f', LT_OPT_BOOL, &foreground, "foreground"},
        {"interval", 'i', LT_OPT_INT, &interval, "interval"},
        {"config", 'c', LT_OPT_STRING, &config, "config"},
    };

    CHECK(lt_options_parse(options, sizeof(options) / sizeof(options[0]), 6, argv, &index) == 0);
    CHECK(foreground);
    CHECK(interval == 300);
    CHECK(strcmp(config, "demo.conf") == 0);
    CHECK(index == 5);
    CHECK(lt_options_parse(options, sizeof(options) / sizeof(options[0]), 2,
                           (char *[]){(char *)"prog", (char *)"--unknown"}, NULL) == -ENOENT);
    CHECK(lt_options_parse(options, sizeof(options) / sizeof(options[0]), 2,
                           (char *[]){(char *)"prog", (char *)"--interval"}, NULL) == -EINVAL);
    return 0;
}
