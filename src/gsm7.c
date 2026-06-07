#include <tools/gsm7.h>

#include <tools/utf.h>

#include <errno.h>
#include <string.h>

#define LT_GSM7_ESC 0x1bu

static const uint32_t lt_gsm7_default_to_unicode[128] = {
    0x0040u, 0x00a3u, 0x0024u, 0x00a5u, 0x00e8u, 0x00e9u, 0x00f9u, 0x00ecu,
    0x00f2u, 0x00c7u, 0x000au, 0x00d8u, 0x00f8u, 0x000du, 0x00c5u, 0x00e5u,
    0x0394u, 0x005fu, 0x03a6u, 0x0393u, 0x039bu, 0x03a9u, 0x03a0u, 0x03a8u,
    0x03a3u, 0x0398u, 0x039eu, 0x0000u, 0x00c6u, 0x00e6u, 0x00dfu, 0x00c9u,
    0x0020u, 0x0021u, 0x0022u, 0x0023u, 0x00a4u, 0x0025u, 0x0026u, 0x0027u,
    0x0028u, 0x0029u, 0x002au, 0x002bu, 0x002cu, 0x002du, 0x002eu, 0x002fu,
    0x0030u, 0x0031u, 0x0032u, 0x0033u, 0x0034u, 0x0035u, 0x0036u, 0x0037u,
    0x0038u, 0x0039u, 0x003au, 0x003bu, 0x003cu, 0x003du, 0x003eu, 0x003fu,
    0x00a1u, 0x0041u, 0x0042u, 0x0043u, 0x0044u, 0x0045u, 0x0046u, 0x0047u,
    0x0048u, 0x0049u, 0x004au, 0x004bu, 0x004cu, 0x004du, 0x004eu, 0x004fu,
    0x0050u, 0x0051u, 0x0052u, 0x0053u, 0x0054u, 0x0055u, 0x0056u, 0x0057u,
    0x0058u, 0x0059u, 0x005au, 0x00c4u, 0x00d6u, 0x00d1u, 0x00dcu, 0x00a7u,
    0x00bfu, 0x0061u, 0x0062u, 0x0063u, 0x0064u, 0x0065u, 0x0066u, 0x0067u,
    0x0068u, 0x0069u, 0x006au, 0x006bu, 0x006cu, 0x006du, 0x006eu, 0x006fu,
    0x0070u, 0x0071u, 0x0072u, 0x0073u, 0x0074u, 0x0075u, 0x0076u, 0x0077u,
    0x0078u, 0x0079u, 0x007au, 0x00e4u, 0x00f6u, 0x00f1u, 0x00fcu, 0x00e0u
};

static int lt_gsm7_extension_to_unicode(unsigned char septet, uint32_t *out_cp)
{
    uint32_t cp = 0u;

    switch (septet) {
    case 0x0au:
        cp = 0x000cu;
        break;
    case 0x14u:
        cp = 0x005eu;
        break;
    case 0x28u:
        cp = 0x007bu;
        break;
    case 0x29u:
        cp = 0x007du;
        break;
    case 0x2fu:
        cp = 0x005cu;
        break;
    case 0x3cu:
        cp = 0x005bu;
        break;
    case 0x3du:
        cp = 0x007eu;
        break;
    case 0x3eu:
        cp = 0x005du;
        break;
    case 0x40u:
        cp = 0x007cu;
        break;
    case 0x65u:
        cp = 0x20acu;
        break;
    default:
        return -EINVAL;
    }
    *out_cp = cp;
    return 0;
}

static int lt_gsm7_unicode_to_default(uint32_t cp, unsigned char *out)
{
    size_t i;

    for (i = 0u; i < 128u; i++) {
        if (lt_gsm7_default_to_unicode[i] == cp && i != LT_GSM7_ESC) {
            *out = (unsigned char)i;
            return 0;
        }
    }
    return -ENOENT;
}

static int lt_gsm7_unicode_to_extension(uint32_t cp, unsigned char *out)
{
    switch (cp) {
    case 0x000cu:
        *out = 0x0au;
        return 0;
    case 0x005eu:
        *out = 0x14u;
        return 0;
    case 0x007bu:
        *out = 0x28u;
        return 0;
    case 0x007du:
        *out = 0x29u;
        return 0;
    case 0x005cu:
        *out = 0x2fu;
        return 0;
    case 0x005bu:
        *out = 0x3cu;
        return 0;
    case 0x007eu:
        *out = 0x3du;
        return 0;
    case 0x005du:
        *out = 0x3eu;
        return 0;
    case 0x007cu:
        *out = 0x40u;
        return 0;
    case 0x20acu:
        *out = 0x65u;
        return 0;
    default:
        return -ENOENT;
    }
}

size_t lt_gsm7_packed_size(size_t septet_count, size_t bit_offset)
{
    size_t bits = bit_offset + septet_count * 7u;

    return (bits + 7u) / 8u;
}

int lt_gsm7_text_to_septets(const char *text, unsigned char *out,
                            size_t out_size, size_t *out_septets)
{
    const char *cursor;
    size_t count = 0u;

    if (text == NULL || out == NULL) {
        return -EINVAL;
    }
    cursor = text;
    while (*cursor != '\0') {
        uint32_t cp;
        unsigned char septet;
        int rc = lt_utf8_next(&cursor, &cp);

        if (rc != 0) {
            return rc;
        }
        if (lt_gsm7_unicode_to_default(cp, &septet) == 0) {
            if (count >= out_size) {
                return -ENOSPC;
            }
            out[count++] = septet;
        } else if (lt_gsm7_unicode_to_extension(cp, &septet) == 0) {
            if (count + 2u > out_size) {
                return -ENOSPC;
            }
            out[count++] = LT_GSM7_ESC;
            out[count++] = septet;
        } else {
            return -EILSEQ;
        }
    }
    if (out_septets != NULL) {
        *out_septets = count;
    }
    return 0;
}

int lt_gsm7_septets_to_text(const unsigned char *septets, size_t septet_count,
                            lt_buf_t *out)
{
    size_t i;

    if ((septets == NULL && septet_count > 0u) || out == NULL) {
        return -EINVAL;
    }
    for (i = 0u; i < septet_count; i++) {
        uint32_t cp;

        if (septets[i] == LT_GSM7_ESC) {
            if (i + 1u >= septet_count ||
                lt_gsm7_extension_to_unicode(septets[i + 1u], &cp) != 0) {
                cp = 0xfffdu;
            } else {
                i++;
            }
        } else {
            cp = lt_gsm7_default_to_unicode[septets[i] & 0x7fu];
            if (cp == 0u) {
                cp = 0xfffdu;
            }
        }
        {
            int rc = lt_utf8_append_codepoint(out, cp);
            if (rc != 0) {
                return rc;
            }
        }
    }
    return 0;
}

int lt_gsm7_pack(const unsigned char *septets, size_t septet_count, size_t bit_offset,
                 unsigned char *out, size_t out_size, size_t *out_len)
{
    size_t total = lt_gsm7_packed_size(septet_count, bit_offset);
    size_t i;

    if ((septets == NULL && septet_count > 0u) || out == NULL || bit_offset > 1024u) {
        return -EINVAL;
    }
    if (out_size < total) {
        return -ENOSPC;
    }
    memset(out, 0, total);
    for (i = 0u; i < septet_count; i++) {
        size_t b;
        unsigned char value = (unsigned char)(septets[i] & 0x7fu);

        for (b = 0u; b < 7u; b++) {
            if ((value & (1u << b)) != 0u) {
                size_t bit = bit_offset + i * 7u + b;
                out[bit / 8u] |= (unsigned char)(1u << (bit % 8u));
            }
        }
    }
    if (out_len != NULL) {
        *out_len = total;
    }
    return 0;
}

int lt_gsm7_unpack(const unsigned char *packed, size_t packed_len, size_t septet_count,
                   size_t bit_offset, unsigned char *out, size_t out_size)
{
    size_t needed = lt_gsm7_packed_size(septet_count, bit_offset);
    size_t i;

    if ((packed == NULL && packed_len > 0u) || out == NULL || bit_offset > 1024u) {
        return -EINVAL;
    }
    if (packed_len < needed) {
        return -EINVAL;
    }
    if (out_size < septet_count) {
        return -ENOSPC;
    }
    for (i = 0u; i < septet_count; i++) {
        size_t b;
        unsigned char value = 0u;

        for (b = 0u; b < 7u; b++) {
            size_t bit = bit_offset + i * 7u + b;
            if ((packed[bit / 8u] & (1u << (bit % 8u))) != 0u) {
                value |= (unsigned char)(1u << b);
            }
        }
        out[i] = value;
    }
    return 0;
}

int lt_gsm7_can_encode(const char *text, size_t *out_septets)
{
    size_t count = 0u;
    const char *cursor;

    if (text == NULL) {
        return -EINVAL;
    }
    cursor = text;
    while (*cursor != '\0') {
        uint32_t cp;
        unsigned char septet;
        int rc = lt_utf8_next(&cursor, &cp);

        if (rc != 0) {
            return rc;
        }
        if (lt_gsm7_unicode_to_default(cp, &septet) == 0) {
            count++;
        } else if (lt_gsm7_unicode_to_extension(cp, &septet) == 0) {
            count += 2u;
        } else {
            return -EILSEQ;
        }
    }
    if (out_septets != NULL) {
        *out_septets = count;
    }
    return 0;
}
