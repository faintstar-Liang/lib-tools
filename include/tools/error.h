#ifndef LT_ERROR_H
#define LT_ERROR_H

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

LT_API int lt_err_from_errno(int errnum);
LT_API const char *lt_strerror(int errnum);

#ifdef __cplusplus
}
#endif

#endif
