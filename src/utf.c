#include <tools/utf.h>

#include <errno.h>

#define LT_UTF_REPLACEMENT 0xfffdu

static void lt_utf16be_put(unsigned char *out, size_t pos, uint16_t unit)
{
    out[pos] = (unsigned char)((unit >> 8u) & 0xffu);
    out[pos + 1u] = (unsigned char)(unit & 0xffu);
}

static uint16_t lt_utf16be_get(const unsigned char *data, size_t pos)
{
    return (uint16_t)(((uint16_t)data[pos] << 8u) | (uint16_t)data[pos + 1u]);
}

int lt_utf8_next(const char **cursor, uint32_t *out_codepoint)
{
    const unsigned char *p;
    uint32_t cp;
    size_t need;

    if (cursor == NULL || *cursor == NULL || out_codepoint == NULL) {
        return -EINVAL;
    }
    p = (const unsigned char *)*cursor;
    if (*p == '\0') {
        return -ENOENT;
    }
    if (p[0] < 0x80u) {
        *out_codepoint = p[0];
        *cursor = (const char *)p + 1;
        return 0;
    }
    if ((p[0] & 0xe0u) == 0xc0u) {
        cp = p[0] & 0x1fu;
        need = 2u;
    } else if ((p[0] & 0xf0u) == 0xe0u) {
        cp = p[0] & 0x0fu;
        need = 3u;
    } else if ((p[0] & 0xf8u) == 0xf0u) {
        cp = p[0] & 0x07u;
        need = 4u;
    } else {
        return -EINVAL;
    }
    {
        size_t i;
        for (i = 1u; i < need; i++) {
            if ((p[i] & 0xc0u) != 0x80u) {
                return -EINVAL;
            }
            cp = (cp << 6u) | (uint32_t)(p[i] & 0x3fu);
        }
    }
    if ((need == 2u && cp < 0x80u) ||
        (need == 3u && cp < 0x800u) ||
        (need == 4u && cp < 0x10000u) ||
        cp > 0x10ffffu ||
        (cp >= 0xd800u && cp <= 0xdfffu)) {
        return -EINVAL;
    }
    *out_codepoint = cp;
    *cursor = (const char *)p + need;
    return 0;
}

int lt_utf8_append_codepoint(lt_buf_t *out, uint32_t codepoint)
{
    unsigned char bytes[4];
    size_t len;

    if (out == NULL || codepoint > 0x10ffffu ||
        (codepoint >= 0xd800u && codepoint <= 0xdfffu)) {
        return -EINVAL;
    }
    if (codepoint < 0x80u) {
        bytes[0] = (unsigned char)codepoint;
        len = 1u;
    } else if (codepoint < 0x800u) {
        bytes[0] = (unsigned char)(0xc0u | (codepoint >> 6u));
        bytes[1] = (unsigned char)(0x80u | (codepoint & 0x3fu));
        len = 2u;
    } else if (codepoint < 0x10000u) {
        bytes[0] = (unsigned char)(0xe0u | (codepoint >> 12u));
        bytes[1] = (unsigned char)(0x80u | ((codepoint >> 6u) & 0x3fu));
        bytes[2] = (unsigned char)(0x80u | (codepoint & 0x3fu));
        len = 3u;
    } else {
        bytes[0] = (unsigned char)(0xf0u | (codepoint >> 18u));
        bytes[1] = (unsigned char)(0x80u | ((codepoint >> 12u) & 0x3fu));
        bytes[2] = (unsigned char)(0x80u | ((codepoint >> 6u) & 0x3fu));
        bytes[3] = (unsigned char)(0x80u | (codepoint & 0x3fu));
        len = 4u;
    }
    return lt_buf_append(out, bytes, len);
}

int lt_utf8_to_utf16be(const char *text, lt_utf_mode_t mode,
                       unsigned char *out, size_t out_size, size_t *out_len,
                       size_t *out_units)
{
    const char *cursor;
    size_t len = 0u;
    size_t units = 0u;

    if (text == NULL || out == NULL) {
        return -EINVAL;
    }
    cursor = text;
    while (*cursor != '\0') {
        uint32_t cp;
        int rc = lt_utf8_next(&cursor, &cp);
        if (rc != 0) {
            if (mode != LT_UTF_REPLACE) {
                return rc;
            }
            cursor++;
            cp = LT_UTF_REPLACEMENT;
        }
        if (cp < 0x10000u) {
            if (len + 2u > out_size) {
                return -ENOSPC;
            }
            lt_utf16be_put(out, len, (uint16_t)cp);
            len += 2u;
            units++;
        } else {
            uint32_t v = cp - 0x10000u;
            uint16_t hi = (uint16_t)(0xd800u | (v >> 10u));
            uint16_t lo = (uint16_t)(0xdc00u | (v & 0x3ffu));
            if (len + 4u > out_size) {
                return -ENOSPC;
            }
            lt_utf16be_put(out, len, hi);
            lt_utf16be_put(out, len + 2u, lo);
            len += 4u;
            units += 2u;
        }
    }
    if (out_len != NULL) {
        *out_len = len;
    }
    if (out_units != NULL) {
        *out_units = units;
    }
    return 0;
}

int lt_utf16be_to_utf8(const unsigned char *data, size_t len, lt_utf_mode_t mode,
                       lt_buf_t *out, size_t *out_units)
{
    size_t i = 0u;
    size_t units = 0u;

    if ((data == NULL && len > 0u) || out == NULL || (len % 2u) != 0u) {
        return -EINVAL;
    }
    while (i < len) {
        uint16_t unit = lt_utf16be_get(data, i);
        uint32_t cp = unit;
        i += 2u;
        units++;
        if (unit >= 0xd800u && unit <= 0xdbffu) {
            uint16_t low;
            if (i + 2u > len) {
                if (mode != LT_UTF_REPLACE) {
                    return -EINVAL;
                }
                cp = LT_UTF_REPLACEMENT;
            } else {
                low = lt_utf16be_get(data, i);
                if (low < 0xdc00u || low > 0xdfffu) {
                    if (mode != LT_UTF_REPLACE) {
                        return -EINVAL;
                    }
                    cp = LT_UTF_REPLACEMENT;
                } else {
                    cp = 0x10000u + ((((uint32_t)unit - 0xd800u) << 10u) |
                                      ((uint32_t)low - 0xdc00u));
                    i += 2u;
                    units++;
                }
            }
        } else if (unit >= 0xdc00u && unit <= 0xdfffu) {
            if (mode != LT_UTF_REPLACE) {
                return -EINVAL;
            }
            cp = LT_UTF_REPLACEMENT;
        }
        {
            int rc = lt_utf8_append_codepoint(out, cp);
            if (rc != 0) {
                return rc;
            }
        }
    }
    if (out_units != NULL) {
        *out_units = units;
    }
    return 0;
}

int lt_utf8_count_utf16_units(const char *text, lt_utf_mode_t mode, size_t *out_units)
{
    const char *cursor;
    size_t units = 0u;

    if (text == NULL || out_units == NULL) {
        return -EINVAL;
    }
    cursor = text;
    while (*cursor != '\0') {
        uint32_t cp;
        int rc = lt_utf8_next(&cursor, &cp);
        if (rc != 0) {
            if (mode != LT_UTF_REPLACE) {
                return rc;
            }
            cursor++;
            cp = LT_UTF_REPLACEMENT;
        }
        units += cp < 0x10000u ? 1u : 2u;
    }
    *out_units = units;
    return 0;
}
