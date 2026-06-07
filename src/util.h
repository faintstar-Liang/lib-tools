#ifndef LT_UTIL_H
#define LT_UTIL_H

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static inline int lt_errno_result(void)
{
    return errno == 0 ? -EINVAL : -errno;
}

static inline char *lt_strdup_local(const char *value)
{
    size_t len;
    char *copy;

    if (value == NULL) {
        value = "";
    }

    len = strlen(value) + 1u;
    copy = (char *)malloc(len);
    if (copy == NULL) {
        return NULL;
    }

    memcpy(copy, value, len);
    return copy;
}

#endif
