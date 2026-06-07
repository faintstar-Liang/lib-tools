#include <tools/metrics.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

int lt_metrics_escape_label_value(const char *value, char *out, size_t out_size)
{
    size_t pos = 0u;
    const unsigned char *p;

    if (value == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    for (p = (const unsigned char *)value; *p != '\0'; p++) {
        const char *rep = NULL;
        char raw[2];

        if (*p == '\\') {
            rep = "\\\\";
        } else if (*p == '"') {
            rep = "\\\"";
        } else if (*p == '\n') {
            rep = "\\n";
        } else {
            raw[0] = (char)*p;
            raw[1] = '\0';
            rep = raw;
        }
        if (pos + strlen(rep) + 1u > out_size) {
            return -ENOSPC;
        }
        strcpy(out + pos, rep);
        pos += strlen(rep);
    }
    out[pos] = '\0';
    return 0;
}

int lt_metrics_append_help(lt_buf_t *out, const char *name, const char *help)
{
    if (out == NULL || name == NULL || help == NULL) {
        return -EINVAL;
    }
    return lt_buf_appendf(out, "# HELP %s %s\n", name, help);
}

int lt_metrics_append_type(lt_buf_t *out, const char *name, const char *type)
{
    if (out == NULL || name == NULL || type == NULL) {
        return -EINVAL;
    }
    return lt_buf_appendf(out, "# TYPE %s %s\n", name, type);
}

int lt_metrics_append_sample(lt_buf_t *out, const char *name, const char *labels,
                             double value)
{
    if (out == NULL || name == NULL || !isfinite(value)) {
        return -EINVAL;
    }
    if (labels != NULL && labels[0] != '\0') {
        return lt_buf_appendf(out, "%s{%s} %.17g\n", name, labels, value);
    }
    return lt_buf_appendf(out, "%s %.17g\n", name, value);
}

int lt_metrics_append_counter(lt_buf_t *out, const char *name, const char *labels,
                              uint64_t value)
{
    if (out == NULL || name == NULL) {
        return -EINVAL;
    }
    if (labels != NULL && labels[0] != '\0') {
        return lt_buf_appendf(out, "%s{%s} %llu\n", name, labels, (unsigned long long)value);
    }
    return lt_buf_appendf(out, "%s %llu\n", name, (unsigned long long)value);
}
