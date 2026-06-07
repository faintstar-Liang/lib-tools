#include <tools/error.h>

#include <errno.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    CHECK(lt_err_from_errno(0) == 0);
    CHECK(lt_err_from_errno(EINVAL) == -EINVAL);
    CHECK(lt_err_from_errno(-ENOENT) == -ENOENT);
    CHECK(strcmp(lt_strerror(0), "success") == 0);
    CHECK(strstr(lt_strerror(-EINVAL), "Invalid") != NULL || strstr(lt_strerror(-EINVAL), "invalid") != NULL);
    return 0;
}
