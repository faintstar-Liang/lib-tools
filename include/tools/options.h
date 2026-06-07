#ifndef LT_OPTIONS_H
#define LT_OPTIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum lt_option_type {
    LT_OPT_BOOL = 0,
    LT_OPT_INT = 1,
    LT_OPT_STRING = 2
} lt_option_type_t;

typedef struct lt_option {
    const char *long_name;
    char short_name;
    lt_option_type_t type;
    void *value;
    const char *help;
} lt_option_t;

LT_API int lt_options_parse(const lt_option_t *options, size_t option_count, int argc, char **argv, int *out_index);
LT_API void lt_options_print_usage(FILE *stream, const char *program, const lt_option_t *options, size_t option_count);

#ifdef __cplusplus
}
#endif

#endif
