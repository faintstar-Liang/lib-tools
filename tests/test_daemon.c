#include <tools/daemon.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    char path[] = "/tmp/libtools-pid-XXXXXX";
    int fd;
    lt_pidfile_t *first = NULL;
    lt_pidfile_t *second = NULL;
    lt_pidfile_t *applied = NULL;
    lt_daemon_options_t options;

    fd = mkstemp(path);
    CHECK(fd >= 0);
    close(fd);
    unlink(path);

    CHECK(lt_pidfile_create(path, &first) == 0);
    CHECK(lt_pidfile_path(first) != NULL);
    CHECK(lt_pidfile_create(path, &second) < 0);
    CHECK(second == NULL);
    CHECK(lt_pidfile_remove(first) == 0);
    lt_pidfile_free(first);

    options.foreground = true;
    options.pidfile = path;
    options.work_dir = NULL;
    options.umask_value = 022;
    options.close_stdio = false;
    CHECK(lt_daemon_apply(&options, &applied) == 0);
    CHECK(applied != NULL);
    lt_pidfile_free(applied);

    unlink(path);
    return 0;
}
