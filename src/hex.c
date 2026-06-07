#include <tools/hex.h>

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static int lt_hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

int lt_hex_encode(const void *data, size_t len, bool uppercase, char *out, size_t out_size)
{
    const unsigned char *bytes = (const unsigned char *)data;
    const char *hex = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
    size_t i;

    if ((bytes == NULL && len > 0u) || out == NULL) {
        return -EINVAL;
    }
    if (out_size < len * 2u + 1u) {
        return -ENOSPC;
    }
    for (i = 0u; i < len; i++) {
        out[i * 2u] = hex[(bytes[i] >> 4u) & 0x0fu];
        out[i * 2u + 1u] = hex[bytes[i] & 0x0fu];
    }
    out[len * 2u] = '\0';
    return 0;
}

int lt_hex_decode(const char *text, void *out, size_t out_size, size_t *out_len)
{
    unsigned char *dst = (unsigned char *)out;
    int high = -1;
    size_t o = 0u;
    const char *p;

    if (text == NULL || out == NULL) {
        return -EINVAL;
    }
    for (p = text; *p != '\0'; p++) {
        int value;

        if (isspace((unsigned char)*p) || *p == ':' || *p == '-' || *p == ',') {
            continue;
        }
        if (*p == '0' && (p[1] == 'x' || p[1] == 'X')) {
            p++;
            continue;
        }
        value = lt_hex_value(*p);
        if (value < 0) {
            return -EINVAL;
        }
        if (high < 0) {
            high = value;
        } else {
            if (o >= out_size) {
                return -ENOSPC;
            }
            dst[o++] = (unsigned char)((high << 4u) | value);
            high = -1;
        }
    }
    if (high >= 0) {
        return -EINVAL;
    }
    if (out_len != NULL) {
        *out_len = o;
    }
    return 0;
}

int lt_hex_printable(const void *data, size_t len, char *out, size_t out_size)
{
    const unsigned char *bytes = (const unsigned char *)data;
    size_t i;

    if ((bytes == NULL && len > 0u) || out == NULL) {
        return -EINVAL;
    }
    if (out_size < len + 1u) {
        return -ENOSPC;
    }
    for (i = 0u; i < len; i++) {
        out[i] = isprint(bytes[i]) ? (char)bytes[i] : '.';
    }
    out[len] = '\0';
    return 0;
}

int lt_hex_dump_line(const void *data, size_t len, uint64_t offset, char *out, size_t out_size)
{
    const unsigned char *bytes = (const unsigned char *)data;
    char ascii[17];
    size_t pos = 0u;
    size_t i;
    int n;

    if ((bytes == NULL && len > 0u) || out == NULL || out_size == 0u || len > 16u) {
        return -EINVAL;
    }
    n = snprintf(out + pos, out_size - pos, "%08llx  ", (unsigned long long)offset);
    if (n < 0 || (size_t)n >= out_size - pos) {
        return -ENOSPC;
    }
    pos += (size_t)n;
    for (i = 0u; i < 16u; i++) {
        if (i < len) {
            n = snprintf(out + pos, out_size - pos, "%02x ", bytes[i]);
        } else {
            n = snprintf(out + pos, out_size - pos, "   ");
        }
        if (n < 0 || (size_t)n >= out_size - pos) {
            return -ENOSPC;
        }
        pos += (size_t)n;
        if (i == 7u) {
            if (pos + 1u >= out_size) {
                return -ENOSPC;
            }
            out[pos++] = ' ';
            out[pos] = '\0';
        }
    }
    for (i = 0u; i < len; i++) {
        ascii[i] = isprint(bytes[i]) ? (char)bytes[i] : '.';
    }
    ascii[len] = '\0';
    n = snprintf(out + pos, out_size - pos, " |%s|", ascii);
    if (n < 0 || (size_t)n >= out_size - pos) {
        return -ENOSPC;
    }
    return 0;
}
