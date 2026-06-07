#include <tools/base64.h>

#include <stdbool.h>
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

size_t lt_base64_encoded_size(size_t len)
{
    return ((len + 2u) / 3u) * 4u + 1u;
}

size_t lt_base64_decoded_max_size(const char *text)
{
    size_t len;

    if (text == NULL) {
        return 0u;
    }
    len = strlen(text);
    return (len / 4u) * 3u + 3u;
}

int lt_base64_encode(const void *input, size_t len, char *out, size_t out_size)
{
    static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const unsigned char *data = (const unsigned char *)input;
    size_t i;
    size_t o = 0u;

    if ((data == NULL && len > 0u) || out == NULL) {
        return -EINVAL;
    }
    if (out_size < lt_base64_encoded_size(len)) {
        return -ENOSPC;
    }

    for (i = 0u; i < len; i += 3u) {
        uint32_t chunk = ((uint32_t)data[i] << 16u);
        if (i + 1u < len) {
            chunk |= ((uint32_t)data[i + 1u] << 8u);
        }
        if (i + 2u < len) {
            chunk |= (uint32_t)data[i + 2u];
        }
        out[o++] = table[(chunk >> 18u) & 0x3fu];
        out[o++] = table[(chunk >> 12u) & 0x3fu];
        out[o++] = i + 1u < len ? table[(chunk >> 6u) & 0x3fu] : '=';
        out[o++] = i + 2u < len ? table[chunk & 0x3fu] : '=';
    }
    out[o] = '\0';
    return 0;
}

static int lt_base64_value(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

int lt_base64_decode(const char *text, void *out, size_t out_size, size_t *out_len)
{
    unsigned char *dst = (unsigned char *)out;
    int quartet[4];
    size_t q = 0u;
    size_t o = 0u;
    const unsigned char *p;
    bool seen_padding = false;

    if (text == NULL || out == NULL) {
        return -EINVAL;
    }

    for (p = (const unsigned char *)text; *p != '\0'; p++) {
        int value;

        if (isspace(*p)) {
            continue;
        }
        if (*p == '=') {
            value = -2;
            seen_padding = true;
        } else {
            if (seen_padding) {
                return -EINVAL;
            }
            value = lt_base64_value(*p);
            if (value < 0) {
                return -EINVAL;
            }
        }
        quartet[q++] = value;
        if (q == 4u) {
            uint32_t chunk;
            int pad = 0;

            if (quartet[0] < 0 || quartet[1] < 0) {
                return -EINVAL;
            }
            if (quartet[2] == -2) {
                pad++;
            }
            if (quartet[3] == -2) {
                pad++;
            }
            if (pad == 1 && quartet[2] == -2) {
                return -EINVAL;
            }
            chunk = ((uint32_t)quartet[0] << 18u) |
                    ((uint32_t)quartet[1] << 12u) |
                    (uint32_t)((quartet[2] < 0 ? 0 : quartet[2]) << 6u) |
                    (uint32_t)(quartet[3] < 0 ? 0 : quartet[3]);
            if (o + 3u - (size_t)pad > out_size) {
                return -ENOSPC;
            }
            dst[o++] = (unsigned char)(chunk >> 16u);
            if (pad < 2) {
                dst[o++] = (unsigned char)(chunk >> 8u);
            }
            if (pad < 1) {
                dst[o++] = (unsigned char)chunk;
            }
            q = 0u;
        }
    }
    if (q != 0u) {
        return -EINVAL;
    }
    if (out_len != NULL) {
        *out_len = o;
    }
    return 0;
}
