#ifndef LT_DOMAIN_H
#define LT_DOMAIN_H

#include <stdbool.h>
#include <stddef.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_DOMAIN_NAME_LEN 256

LT_API int lt_domain_normalize(const char *input, char *out, size_t out_size);
LT_API bool lt_domain_is_suffix(const char *domain, const char *suffix);
LT_API bool lt_domain_is_subdomain(const char *domain, const char *suffix);

#ifdef __cplusplus
}
#endif

#endif
