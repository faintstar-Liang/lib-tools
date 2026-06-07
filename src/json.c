#include <tools/json.h>

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static const char *lt_json_skip_ws(const char *p)
{
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    return p;
}

static int lt_json_append_hex_escape(lt_buf_t *buf, unsigned char c)
{
    static const char hex[] = "0123456789abcdef";
    char text[7];

    text[0] = '\\';
    text[1] = 'u';
    text[2] = '0';
    text[3] = '0';
    text[4] = hex[(c >> 4) & 0x0f];
    text[5] = hex[c & 0x0f];
    text[6] = '\0';
    return lt_buf_append_cstr(buf, text);
}

int lt_json_append_escaped(lt_buf_t *buf, const char *text)
{
    const unsigned char *cursor;
    int rc;

    if (buf == NULL) {
        return -EINVAL;
    }
    if (text == NULL) {
        text = "";
    }

    for (cursor = (const unsigned char *)text; *cursor != '\0'; cursor++) {
        switch (*cursor) {
        case '"':
            rc = lt_buf_append_cstr(buf, "\\\"");
            break;
        case '\\':
            rc = lt_buf_append_cstr(buf, "\\\\");
            break;
        case '\b':
            rc = lt_buf_append_cstr(buf, "\\b");
            break;
        case '\f':
            rc = lt_buf_append_cstr(buf, "\\f");
            break;
        case '\n':
            rc = lt_buf_append_cstr(buf, "\\n");
            break;
        case '\r':
            rc = lt_buf_append_cstr(buf, "\\r");
            break;
        case '\t':
            rc = lt_buf_append_cstr(buf, "\\t");
            break;
        default:
            if (*cursor < 0x20u) {
                rc = lt_json_append_hex_escape(buf, *cursor);
            } else {
                rc = lt_buf_append(buf, cursor, 1u);
            }
            break;
        }
        if (rc != 0) {
            return rc;
        }
    }

    return 0;
}

int lt_json_append_string(lt_buf_t *buf, const char *text)
{
    int rc;

    rc = lt_buf_append_cstr(buf, "\"");
    if (rc != 0) {
        return rc;
    }
    rc = lt_json_append_escaped(buf, text);
    if (rc != 0) {
        return rc;
    }
    return lt_buf_append_cstr(buf, "\"");
}

static int lt_json_append_key(lt_buf_t *buf, const char *key, bool comma)
{
    int rc;

    if (comma) {
        rc = lt_buf_append_cstr(buf, ",");
        if (rc != 0) {
            return rc;
        }
    }
    rc = lt_json_append_string(buf, key);
    if (rc != 0) {
        return rc;
    }
    return lt_buf_append_cstr(buf, ":");
}

int lt_json_append_key_string(lt_buf_t *buf, const char *key, const char *value, bool comma)
{
    int rc = lt_json_append_key(buf, key, comma);
    if (rc != 0) {
        return rc;
    }
    return lt_json_append_string(buf, value);
}

int lt_json_append_key_int(lt_buf_t *buf, const char *key, int64_t value, bool comma)
{
    int rc = lt_json_append_key(buf, key, comma);
    if (rc != 0) {
        return rc;
    }
    return lt_buf_appendf(buf, "%lld", (long long)value);
}

int lt_json_append_key_bool(lt_buf_t *buf, const char *key, bool value, bool comma)
{
    int rc = lt_json_append_key(buf, key, comma);
    if (rc != 0) {
        return rc;
    }
    return lt_buf_append_cstr(buf, value ? "true" : "false");
}

static int lt_json_read_string(const char **cursor, char *out, size_t out_size)
{
    const char *p = *cursor;
    size_t len = 0u;

    if (*p != '"' || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    p++;
    while (*p != '\0' && *p != '"') {
        char c = *p++;
        if (c == '\\') {
            c = *p++;
            switch (c) {
            case '"':
            case '\\':
            case '/':
                break;
            case 'b':
                c = '\b';
                break;
            case 'f':
                c = '\f';
                break;
            case 'n':
                c = '\n';
                break;
            case 'r':
                c = '\r';
                break;
            case 't':
                c = '\t';
                break;
            default:
                return -EINVAL;
            }
        }
        if (len + 1u >= out_size) {
            return -ENOSPC;
        }
        out[len++] = c;
    }
    if (*p != '"') {
        return -EINVAL;
    }
    out[len] = '\0';
    *cursor = p + 1;
    return 0;
}

static int lt_json_skip_string(const char **cursor)
{
    const char *p = *cursor;

    if (*p != '"') {
        return -EINVAL;
    }
    p++;
    while (*p != '\0') {
        if (*p == '\\') {
            p++;
            if (*p == '\0') {
                return -EINVAL;
            }
            p++;
            continue;
        }
        if (*p == '"') {
            *cursor = p + 1;
            return 0;
        }
        p++;
    }
    return -EINVAL;
}

static int lt_json_skip_value(const char **cursor)
{
    const char *p = lt_json_skip_ws(*cursor);

    if (*p == '"') {
        int rc = lt_json_skip_string(&p);
        if (rc != 0) {
            return rc;
        }
        *cursor = p;
        return 0;
    }
    while (*p != '\0' && *p != ',' && *p != '}') {
        p++;
    }
    *cursor = p;
    return 0;
}

static int lt_json_find_key(const char *json, const char *key, const char **out_value)
{
    const char *p;

    if (json == NULL || key == NULL || out_value == NULL) {
        return -EINVAL;
    }

    p = lt_json_skip_ws(json);
    if (*p != '{') {
        return -EINVAL;
    }
    p++;

    while (*p != '\0') {
        char found[128];
        int rc;

        p = lt_json_skip_ws(p);
        if (*p == '}') {
            break;
        }
        rc = lt_json_read_string(&p, found, sizeof(found));
        if (rc != 0) {
            return rc;
        }
        p = lt_json_skip_ws(p);
        if (*p != ':') {
            return -EINVAL;
        }
        p++;
        p = lt_json_skip_ws(p);
        if (strcmp(found, key) == 0) {
            *out_value = p;
            return 0;
        }
        rc = lt_json_skip_value(&p);
        if (rc != 0) {
            return rc;
        }
        p = lt_json_skip_ws(p);
        if (*p == ',') {
            p++;
        }
    }

    return -ENOENT;
}

int lt_json_get_string(const char *json, const char *key, char *out, size_t out_size)
{
    const char *value;
    int rc = lt_json_find_key(json, key, &value);
    if (rc != 0) {
        return rc;
    }
    return lt_json_read_string(&value, out, out_size);
}

int lt_json_get_int64(const char *json, const char *key, int64_t *out_value)
{
    const char *value;
    char *end = NULL;
    long long parsed;
    int rc;

    if (out_value == NULL) {
        return -EINVAL;
    }

    rc = lt_json_find_key(json, key, &value);
    if (rc != 0) {
        return rc;
    }

    parsed = strtoll(value, &end, 10);
    if (end == value) {
        return -EINVAL;
    }
    *out_value = (int64_t)parsed;
    return 0;
}

int lt_json_get_bool(const char *json, const char *key, bool *out_value)
{
    const char *value;
    int rc;

    if (out_value == NULL) {
        return -EINVAL;
    }

    rc = lt_json_find_key(json, key, &value);
    if (rc != 0) {
        return rc;
    }
    if (strncmp(value, "true", 4u) == 0) {
        *out_value = true;
        return 0;
    }
    if (strncmp(value, "false", 5u) == 0) {
        *out_value = false;
        return 0;
    }
    return -EINVAL;
}
