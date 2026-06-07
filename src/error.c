#include <tools/error.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

int lt_err_from_errno(int errnum)
{
    if (errnum == 0) {
        return 0;
    }

    return errnum < 0 ? errnum : -errnum;
}

const char *lt_strerror(int errnum)
{
    int normalized;

    if (errnum == 0) {
        return "success";
    }

    normalized = abs(errnum);
    return strerror(normalized);
}
