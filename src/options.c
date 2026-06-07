#include <tools/options.h>

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const lt_option_t *lt_find_long_option(const lt_option_t *options, size_t count, const char *name, size_t name_len)
{
    size_t i;

    for (i = 0; i < count; i++) {
        if (options[i].long_name != NULL &&
            strlen(options[i].long_name) == name_len &&
            strncmp(options[i].long_name, name, name_len) == 0) {
            return &options[i];
        }
    }

    return NULL;
}

static const lt_option_t *lt_find_short_option(const lt_option_t *options, size_t count, char name)
{
    size_t i;

    for (i = 0; i < count; i++) {
        if (options[i].short_name == name && name != '\0') {
            return &options[i];
        }
    }

    return NULL;
}

static int lt_store_option_value(const lt_option_t *option, const char *value)
{
    char *end = NULL;
    long parsed;

    if (option == NULL || option->value == NULL) {
        return -EINVAL;
    }

    switch (option->type) {
    case LT_OPT_BOOL:
        *(bool *)option->value = true;
        return 0;
    case LT_OPT_INT:
        if (value == NULL) {
            return -EINVAL;
        }
        errno = 0;
        parsed = strtol(value, &end, 10);
        if (errno != 0 || end == value || *end != '\0' || parsed < INT_MIN || parsed > INT_MAX) {
            return -EINVAL;
        }
        *(int *)option->value = (int)parsed;
        return 0;
    case LT_OPT_STRING:
        if (value == NULL) {
            return -EINVAL;
        }
        *(const char **)option->value = value;
        return 0;
    default:
        return -EINVAL;
    }
}

int lt_options_parse(const lt_option_t *options, size_t option_count, int argc, char **argv, int *out_index)
{
    int i;

    if (argc < 0 || argv == NULL || (option_count > 0u && options == NULL)) {
        return -EINVAL;
    }

    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const lt_option_t *option;
        const char *value = NULL;

        if (arg == NULL || strcmp(arg, "--") == 0) {
            i++;
            break;
        }

        if (arg[0] != '-' || arg[1] == '\0') {
            break;
        }

        if (arg[1] == '-') {
            const char *name = arg + 2;
            const char *equals = strchr(name, '=');
            size_t name_len = equals == NULL ? strlen(name) : (size_t)(equals - name);

            option = lt_find_long_option(options, option_count, name, name_len);
            if (option == NULL) {
                return -ENOENT;
            }

            if (option->type != LT_OPT_BOOL) {
                if (equals != NULL) {
                    value = equals + 1;
                } else {
                    if (i + 1 >= argc) {
                        return -EINVAL;
                    }
                    value = argv[++i];
                }
            }
        } else {
            if (arg[2] != '\0' && arg[2] != '=') {
                return -EINVAL;
            }

            option = lt_find_short_option(options, option_count, arg[1]);
            if (option == NULL) {
                return -ENOENT;
            }

            if (option->type != LT_OPT_BOOL) {
                if (arg[2] == '=') {
                    value = arg + 3;
                } else {
                    if (i + 1 >= argc) {
                        return -EINVAL;
                    }
                    value = argv[++i];
                }
            }
        }

        if (lt_store_option_value(option, value) != 0) {
            return -EINVAL;
        }
    }

    if (out_index != NULL) {
        *out_index = i;
    }

    return 0;
}

void lt_options_print_usage(FILE *stream, const char *program, const lt_option_t *options, size_t option_count)
{
    size_t i;
    FILE *out = stream == NULL ? stderr : stream;

    fprintf(out, "Usage: %s [options]\n", program == NULL ? "program" : program);
    for (i = 0; i < option_count; i++) {
        const lt_option_t *option = &options[i];
        const char *type_name = "";

        if (option->type == LT_OPT_INT) {
            type_name = " <int>";
        } else if (option->type == LT_OPT_STRING) {
            type_name = " <value>";
        }

        if (option->short_name != '\0' && option->long_name != NULL) {
            fprintf(out, "  -%c, --%s%s\t%s\n", option->short_name, option->long_name, type_name,
                    option->help == NULL ? "" : option->help);
        } else if (option->short_name != '\0') {
            fprintf(out, "  -%c%s\t%s\n", option->short_name, type_name, option->help == NULL ? "" : option->help);
        } else if (option->long_name != NULL) {
            fprintf(out, "      --%s%s\t%s\n", option->long_name, type_name, option->help == NULL ? "" : option->help);
        }
    }
}
