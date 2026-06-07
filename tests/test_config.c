#include <tools/config.h>

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    char path[] = "/tmp/libtools-config-XXXXXX";
    FILE *file;
    int fd;
    lt_config_t *config = NULL;
    const char *value = NULL;
    int number = 0;
    bool enabled = false;

    fd = mkstemp(path);
    CHECK(fd >= 0);
    file = fdopen(fd, "w");
    CHECK(file != NULL);
    fprintf(file, "# comment\n");
    fprintf(file, "root = base\n");
    fprintf(file, "[daemon]\n");
    fprintf(file, "interval_ms = 250\n");
    fprintf(file, "enabled = yes\n");
    fprintf(file, "name = minid ; trailing comment\n");
    CHECK(fclose(file) == 0);

    CHECK(lt_config_load(path, &config) == 0);
    CHECK(lt_config_get_string(config, NULL, "root", &value) == 0);
    CHECK(strcmp(value, "base") == 0);
    CHECK(lt_config_get_string(config, "daemon", "name", &value) == 0);
    CHECK(strcmp(value, "minid") == 0);
    CHECK(lt_config_get_int(config, "daemon", "interval_ms", &number) == 0);
    CHECK(number == 250);
    CHECK(lt_config_get_bool(config, "daemon", "enabled", &enabled) == 0);
    CHECK(enabled);
    CHECK(lt_config_get_string(config, "daemon", "missing", &value) == -ENOENT);
    CHECK(lt_config_set_string(config, "daemon", "interval_ms", "500") == 0);
    CHECK(lt_config_get_int(config, "daemon", "interval_ms", &number) == 0);
    CHECK(number == 500);

    lt_config_free(config);
    unlink(path);
    return 0;
}
