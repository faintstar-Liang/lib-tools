#include <tools/sms.h>

#include <tools/gsm7.h>
#include <tools/hex.h>
#include <tools/json.h>
#include <tools/utf.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define LT_SMS_USER_DATA_OCTETS 140u

typedef struct lt_sms_cursor {
    const unsigned char *data;
    size_t len;
    size_t pos;
} lt_sms_cursor_t;

static int lt_sms_read_u8(lt_sms_cursor_t *cursor, uint8_t *out)
{
    if (cursor == NULL || out == NULL || cursor->pos >= cursor->len) {
        return -EINVAL;
    }
    *out = cursor->data[cursor->pos++];
    return 0;
}

static int lt_sms_read_bytes(lt_sms_cursor_t *cursor, size_t len, const unsigned char **out)
{
    if (cursor == NULL || out == NULL || len > cursor->len - cursor->pos) {
        return -EINVAL;
    }
    *out = cursor->data + cursor->pos;
    cursor->pos += len;
    return 0;
}

static int lt_sms_digit_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c == '*') {
        return 10;
    }
    if (c == '#') {
        return 11;
    }
    if (c == 'a' || c == 'A') {
        return 12;
    }
    if (c == 'b' || c == 'B') {
        return 13;
    }
    if (c == 'c' || c == 'C') {
        return 14;
    }
    return -1;
}

static char lt_sms_digit_char(unsigned value)
{
    static const char digits[] = "0123456789*#abc";

    return value < 15u ? digits[value] : '\0';
}

static int lt_sms_decode_address(const unsigned char *data, size_t bytes, uint8_t digits,
                                 uint8_t toa, char *out, size_t out_size)
{
    size_t pos = 0u;
    uint8_t i;

    if ((data == NULL && bytes > 0u) || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    if ((toa & 0x90u) == 0x90u) {
        if (pos + 1u >= out_size) {
            return -ENOSPC;
        }
        out[pos++] = '+';
    }
    for (i = 0u; i < digits; i++) {
        unsigned nibble;
        char c;

        if ((size_t)(i / 2u) >= bytes) {
            return -EINVAL;
        }
        if ((i % 2u) == 0u) {
            nibble = data[i / 2u] & 0x0fu;
        } else {
            nibble = (data[i / 2u] >> 4u) & 0x0fu;
        }
        if (nibble == 0x0fu) {
            break;
        }
        c = lt_sms_digit_char(nibble);
        if (c == '\0') {
            return -EINVAL;
        }
        if (pos + 1u >= out_size) {
            return -ENOSPC;
        }
        out[pos++] = c;
    }
    out[pos] = '\0';
    return 0;
}

static int lt_sms_encode_address(const char *number, uint8_t *out_digits, uint8_t *out_toa,
                                 unsigned char *out, size_t out_size, size_t *out_bytes)
{
    unsigned char nibbles[LT_SMS_MAX_ADDR];
    size_t digits = 0u;
    size_t i;
    const char *p;

    if (number == NULL || number[0] == '\0' || out_digits == NULL ||
        out_toa == NULL || out == NULL || out_bytes == NULL) {
        return -EINVAL;
    }
    *out_toa = number[0] == '+' ? 0x91u : 0x81u;
    p = number[0] == '+' ? number + 1 : number;
    while (*p != '\0') {
        int value;

        if (*p == ' ' || *p == '-' || *p == '(' || *p == ')') {
            p++;
            continue;
        }
        value = lt_sms_digit_value(*p++);
        if (value < 0) {
            return -EINVAL;
        }
        if (digits >= sizeof(nibbles) || digits > 255u) {
            return -ENOSPC;
        }
        nibbles[digits++] = (unsigned char)value;
    }
    if (digits == 0u || (digits + 1u) / 2u > out_size) {
        return digits == 0u ? -EINVAL : -ENOSPC;
    }
    for (i = 0u; i < (digits + 1u) / 2u; i++) {
        unsigned low = nibbles[i * 2u];
        unsigned high = i * 2u + 1u < digits ? nibbles[i * 2u + 1u] : 0x0fu;
        out[i] = (unsigned char)(low | (high << 4u));
    }
    *out_digits = (uint8_t)digits;
    *out_bytes = (digits + 1u) / 2u;
    return 0;
}

static int lt_sms_decode_smsc(lt_sms_cursor_t *cursor, char *out, size_t out_size)
{
    uint8_t len;
    uint8_t toa;
    const unsigned char *addr;

    if (lt_sms_read_u8(cursor, &len) != 0) {
        return -EINVAL;
    }
    if (out != NULL && out_size > 0u) {
        out[0] = '\0';
    }
    if (len == 0u) {
        return 0;
    }
    if (len > cursor->len - cursor->pos || lt_sms_read_u8(cursor, &toa) != 0) {
        return -EINVAL;
    }
    if (lt_sms_read_bytes(cursor, (size_t)len - 1u, &addr) != 0) {
        return -EINVAL;
    }
    return lt_sms_decode_address(addr, (size_t)len - 1u, (uint8_t)(((size_t)len - 1u) * 2u),
                                 toa, out, out_size);
}

static int lt_sms_encode_smsc(const char *smsc, unsigned char *out, size_t out_size, size_t *out_len)
{
    uint8_t digits;
    uint8_t toa;
    size_t bytes;

    if (out == NULL || out_len == NULL || out_size == 0u) {
        return -EINVAL;
    }
    if (smsc == NULL || smsc[0] == '\0') {
        out[0] = 0u;
        *out_len = 1u;
        return 0;
    }
    if (out_size < 2u) {
        return -ENOSPC;
    }
    if (lt_sms_encode_address(smsc, &digits, &toa, out + 2u, out_size - 2u, &bytes) != 0) {
        return -EINVAL;
    }
    (void)digits;
    if (bytes + 2u > out_size || bytes + 1u > 255u) {
        return -ENOSPC;
    }
    out[0] = (uint8_t)(bytes + 1u);
    out[1] = toa;
    *out_len = bytes + 2u;
    return 0;
}

static int lt_sms_bcd_swap(unsigned char octet)
{
    unsigned ones = octet & 0x0fu;
    unsigned tens = (octet >> 4u) & 0x0fu;

    if (ones > 9u || tens > 9u) {
        return -EINVAL;
    }
    return (int)(ones * 10u + tens);
}

static int lt_sms_decode_scts(const unsigned char *data, char *out, size_t out_size)
{
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
    unsigned tz_low;
    unsigned tz_high;
    bool negative;
    unsigned quarters;
    int tz_minutes;

    if (data == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    year = lt_sms_bcd_swap(data[0]);
    month = lt_sms_bcd_swap(data[1]);
    day = lt_sms_bcd_swap(data[2]);
    hour = lt_sms_bcd_swap(data[3]);
    minute = lt_sms_bcd_swap(data[4]);
    second = lt_sms_bcd_swap(data[5]);
    if (year < 0 || month < 0 || day < 0 || hour < 0 || minute < 0 || second < 0) {
        return -EINVAL;
    }
    tz_low = data[6] & 0x0fu;
    tz_high = (data[6] >> 4u) & 0x0fu;
    negative = (tz_high & 0x08u) != 0u;
    tz_high &= 0x07u;
    if (tz_low > 9u || tz_high > 9u) {
        return -EINVAL;
    }
    quarters = tz_low * 10u + tz_high;
    tz_minutes = (int)quarters * 15;
    if (negative) {
        tz_minutes = -tz_minutes;
    }
    (void)snprintf(out, out_size, "20%02d-%02d-%02dT%02d:%02d:%02d%+03d:%02d",
                   year, month, day, hour, minute, second,
                   tz_minutes / 60, tz_minutes < 0 ? (-tz_minutes) % 60 : tz_minutes % 60);
    return 0;
}

static size_t lt_sms_header_septets(size_t header_bytes)
{
    return (header_bytes * 8u + 6u) / 7u;
}

static int lt_sms_parse_udh(const unsigned char *data, size_t len, lt_sms_message_t *msg,
                            size_t *out_header_bytes)
{
    size_t end;
    size_t pos = 1u;

    if (out_header_bytes != NULL) {
        *out_header_bytes = 0u;
    }
    if (data == NULL || len == 0u || msg == NULL) {
        return -EINVAL;
    }
    end = 1u + (size_t)data[0];
    if (end > len) {
        return -EINVAL;
    }
    if (out_header_bytes != NULL) {
        *out_header_bytes = end;
    }
    while (pos + 2u <= end) {
        unsigned char iei = data[pos++];
        unsigned char iedl = data[pos++];
        if (pos + iedl > end) {
            return -EINVAL;
        }
        if (iei == 0x00u && iedl == 3u) {
            msg->concat.present = true;
            msg->concat.ref16 = false;
            msg->concat.ref = data[pos];
            msg->concat.total = data[pos + 1u];
            msg->concat.seq = data[pos + 2u];
        } else if (iei == 0x08u && iedl == 4u) {
            msg->concat.present = true;
            msg->concat.ref16 = true;
            msg->concat.ref = (uint16_t)(((uint16_t)data[pos] << 8u) | data[pos + 1u]);
            msg->concat.total = data[pos + 2u];
            msg->concat.seq = data[pos + 3u];
        }
        pos += iedl;
    }
    return pos == end ? 0 : -EINVAL;
}

static int lt_sms_decode_user_data(lt_sms_message_t *msg, const unsigned char *data, size_t len)
{
    size_t header_bytes = 0u;
    size_t payload_offset = 0u;

    if (msg == NULL || (data == NULL && len > 0u)) {
        return -EINVAL;
    }
    if (len > sizeof(msg->user_data)) {
        return -ENOSPC;
    }
    if (len > 0u) {
        memcpy(msg->user_data, data, len);
    }
    msg->user_data_bytes = len;
    if (msg->udhi) {
        int rc = lt_sms_parse_udh(data, len, msg, &header_bytes);
        if (rc != 0) {
            return rc;
        }
        payload_offset = header_bytes;
    }
    if (msg->alphabet == LT_SMS_ALPHABET_GSM7) {
        unsigned char septets[LT_SMS_MAX_TEXT];
        size_t header_septets = msg->udhi ? lt_sms_header_septets(header_bytes) : 0u;
        size_t payload_septets;
        lt_buf_t *text = NULL;
        int rc;

        if (msg->user_data_len < header_septets) {
            return -EINVAL;
        }
        payload_septets = (size_t)msg->user_data_len - header_septets;
        if (payload_septets > sizeof(septets)) {
            return -ENOSPC;
        }
        rc = lt_gsm7_unpack(data, len, payload_septets, header_bytes * 8u,
                            septets, sizeof(septets));
        if (rc != 0) {
            return rc;
        }
        rc = lt_buf_new(256u, &text);
        if (rc != 0) {
            return rc;
        }
        rc = lt_gsm7_septets_to_text(septets, payload_septets, text);
        if (rc == 0) {
            (void)snprintf(msg->text, sizeof(msg->text), "%s", lt_buf_data(text));
        }
        lt_buf_free(text);
        return rc;
    }
    if (msg->alphabet == LT_SMS_ALPHABET_UCS2) {
        lt_buf_t *text = NULL;
        int rc = lt_buf_new(256u, &text);
        if (rc != 0) {
            return rc;
        }
        if (payload_offset > len) {
            rc = -EINVAL;
        } else {
            rc = lt_utf16be_to_utf8(data + payload_offset, len - payload_offset,
                                    LT_UTF_REPLACE, text, NULL);
        }
        if (rc == 0) {
            (void)snprintf(msg->text, sizeof(msg->text), "%s", lt_buf_data(text));
        }
        lt_buf_free(text);
        return rc;
    }
    msg->text[0] = '\0';
    return 0;
}

const char *lt_sms_type_name(lt_sms_type_t type)
{
    switch (type) {
    case LT_SMS_TYPE_DELIVER:
        return "deliver";
    case LT_SMS_TYPE_SUBMIT:
        return "submit";
    case LT_SMS_TYPE_UNKNOWN:
    default:
        return "unknown";
    }
}

const char *lt_sms_alphabet_name(lt_sms_alphabet_t alphabet)
{
    switch (alphabet) {
    case LT_SMS_ALPHABET_GSM7:
        return "gsm7";
    case LT_SMS_ALPHABET_8BIT:
        return "8bit";
    case LT_SMS_ALPHABET_UCS2:
        return "ucs2";
    case LT_SMS_ALPHABET_UNKNOWN:
    default:
        return "unknown";
    }
}

lt_sms_alphabet_t lt_sms_dcs_alphabet(uint8_t dcs)
{
    if ((dcs & 0xf0u) == 0xf0u) {
        return (dcs & 0x04u) != 0u ? LT_SMS_ALPHABET_8BIT : LT_SMS_ALPHABET_GSM7;
    }
    switch (dcs & 0x0cu) {
    case 0x00u:
        return LT_SMS_ALPHABET_GSM7;
    case 0x04u:
        return LT_SMS_ALPHABET_8BIT;
    case 0x08u:
        return LT_SMS_ALPHABET_UCS2;
    default:
        return LT_SMS_ALPHABET_UNKNOWN;
    }
}

uint8_t lt_sms_alphabet_dcs(lt_sms_alphabet_t alphabet)
{
    switch (alphabet) {
    case LT_SMS_ALPHABET_8BIT:
        return 0x04u;
    case LT_SMS_ALPHABET_UCS2:
        return 0x08u;
    case LT_SMS_ALPHABET_GSM7:
    case LT_SMS_ALPHABET_UNKNOWN:
    default:
        return 0x00u;
    }
}

int lt_sms_decode_pdu(const unsigned char *pdu, size_t pdu_len, lt_sms_message_t *out_msg)
{
    lt_sms_cursor_t cursor;
    lt_sms_message_t msg;
    uint8_t mti;
    uint8_t addr_digits = 0u;
    uint8_t toa = 0u;
    const unsigned char *addr;
    const unsigned char *ud;
    size_t addr_bytes;
    size_t ud_bytes;
    int rc;

    if ((pdu == NULL && pdu_len > 0u) || pdu_len == 0u || out_msg == NULL) {
        return -EINVAL;
    }
    memset(&msg, 0, sizeof(msg));
    cursor.data = pdu;
    cursor.len = pdu_len;
    cursor.pos = 0u;
    rc = lt_sms_decode_smsc(&cursor, msg.smsc, sizeof(msg.smsc));
    if (rc != 0) {
        return rc;
    }
    rc = lt_sms_read_u8(&cursor, &msg.first_octet);
    if (rc != 0) {
        return rc;
    }
    msg.udhi = (msg.first_octet & 0x40u) != 0u;
    mti = msg.first_octet & 0x03u;
    if (mti == 0u) {
        msg.type = LT_SMS_TYPE_DELIVER;
        rc = lt_sms_read_u8(&cursor, &addr_digits);
        rc = rc != 0 ? rc : lt_sms_read_u8(&cursor, &toa);
        addr_bytes = ((size_t)addr_digits + 1u) / 2u;
        rc = rc != 0 ? rc : lt_sms_read_bytes(&cursor, addr_bytes, &addr);
        rc = rc != 0 ? rc : lt_sms_decode_address(addr, addr_bytes, addr_digits, toa,
                                                   msg.sender, sizeof(msg.sender));
        rc = rc != 0 ? rc : lt_sms_read_u8(&cursor, &msg.pid);
        rc = rc != 0 ? rc : lt_sms_read_u8(&cursor, &msg.dcs);
        if (rc != 0) {
            return rc;
        }
        msg.alphabet = lt_sms_dcs_alphabet(msg.dcs);
        if (cursor.len - cursor.pos < 7u) {
            return -EINVAL;
        }
        rc = lt_sms_decode_scts(cursor.data + cursor.pos, msg.timestamp, sizeof(msg.timestamp));
        cursor.pos += 7u;
        if (rc != 0) {
            return rc;
        }
    } else if (mti == 1u) {
        uint8_t mr;
        uint8_t vpf;

        msg.type = LT_SMS_TYPE_SUBMIT;
        rc = lt_sms_read_u8(&cursor, &mr);
        (void)mr;
        rc = rc != 0 ? rc : lt_sms_read_u8(&cursor, &addr_digits);
        rc = rc != 0 ? rc : lt_sms_read_u8(&cursor, &toa);
        addr_bytes = ((size_t)addr_digits + 1u) / 2u;
        rc = rc != 0 ? rc : lt_sms_read_bytes(&cursor, addr_bytes, &addr);
        rc = rc != 0 ? rc : lt_sms_decode_address(addr, addr_bytes, addr_digits, toa,
                                                   msg.recipient, sizeof(msg.recipient));
        rc = rc != 0 ? rc : lt_sms_read_u8(&cursor, &msg.pid);
        rc = rc != 0 ? rc : lt_sms_read_u8(&cursor, &msg.dcs);
        if (rc != 0) {
            return rc;
        }
        msg.alphabet = lt_sms_dcs_alphabet(msg.dcs);
        vpf = (uint8_t)((msg.first_octet >> 3u) & 0x03u);
        if (vpf == 2u) {
            cursor.pos += 1u;
        } else if (vpf == 1u || vpf == 3u) {
            cursor.pos += 7u;
        }
        if (cursor.pos > cursor.len) {
            return -EINVAL;
        }
    } else {
        msg.type = LT_SMS_TYPE_UNKNOWN;
        return -ENOTSUP;
    }
    rc = lt_sms_read_u8(&cursor, &msg.user_data_len);
    if (rc != 0) {
        return rc;
    }
    ud = cursor.data + cursor.pos;
    ud_bytes = cursor.len - cursor.pos;
    rc = lt_sms_decode_user_data(&msg, ud, ud_bytes);
    if (rc != 0) {
        return rc;
    }
    *out_msg = msg;
    return 0;
}

static int lt_sms_build_udh(const lt_sms_concat_t *concat, unsigned char *out, size_t out_size,
                            size_t *out_len)
{
    if (concat == NULL || out == NULL || out_len == NULL) {
        return -EINVAL;
    }
    if (!concat->present) {
        *out_len = 0u;
        return 0;
    }
    if (concat->total == 0u || concat->seq == 0u || concat->seq > concat->total) {
        return -EINVAL;
    }
    if (concat->ref16) {
        if (out_size < 7u) {
            return -ENOSPC;
        }
        out[0] = 6u;
        out[1] = 0x08u;
        out[2] = 0x04u;
        out[3] = (unsigned char)((concat->ref >> 8u) & 0xffu);
        out[4] = (unsigned char)(concat->ref & 0xffu);
        out[5] = concat->total;
        out[6] = concat->seq;
        *out_len = 7u;
    } else {
        if (out_size < 6u) {
            return -ENOSPC;
        }
        out[0] = 5u;
        out[1] = 0x00u;
        out[2] = 0x03u;
        out[3] = (unsigned char)(concat->ref & 0xffu);
        out[4] = concat->total;
        out[5] = concat->seq;
        *out_len = 6u;
    }
    return 0;
}

int lt_sms_encode_submit(const lt_sms_submit_options_t *options,
                         unsigned char *out_pdu, size_t out_size,
                         size_t *out_pdu_len, size_t *out_tpdu_len)
{
    unsigned char smsc[32];
    unsigned char addr[LT_SMS_MAX_ADDR];
    unsigned char udh[8];
    unsigned char user_data[LT_SMS_USER_DATA_OCTETS];
    unsigned char septets[LT_SMS_MAX_TEXT];
    lt_sms_alphabet_t alphabet;
    uint8_t addr_digits = 0u;
    uint8_t toa = 0u;
    size_t smsc_len = 0u;
    size_t addr_bytes = 0u;
    size_t udh_len = 0u;
    size_t user_data_len = 0u;
    size_t septet_count = 0u;
    size_t pos = 0u;
    uint8_t first_octet = 0x01u;
    uint8_t udl = 0u;
    int rc;

    if (options == NULL || options->to == NULL || out_pdu == NULL ||
        out_pdu_len == NULL || out_tpdu_len == NULL) {
        return -EINVAL;
    }
    alphabet = options->alphabet;
    if (alphabet == LT_SMS_ALPHABET_UNKNOWN) {
        if (options->text != NULL && lt_gsm7_can_encode(options->text, &septet_count) == 0) {
            alphabet = LT_SMS_ALPHABET_GSM7;
        } else {
            alphabet = LT_SMS_ALPHABET_UCS2;
        }
    }
    rc = lt_sms_encode_smsc(options->smsc, smsc, sizeof(smsc), &smsc_len);
    rc = rc != 0 ? rc : lt_sms_encode_address(options->to, &addr_digits, &toa,
                                               addr, sizeof(addr), &addr_bytes);
    rc = rc != 0 ? rc : lt_sms_build_udh(&options->concat, udh, sizeof(udh), &udh_len);
    if (rc != 0) {
        return rc;
    }
    if (udh_len > 0u) {
        first_octet |= 0x40u;
    }
    if (options->request_status_report) {
        first_octet |= 0x20u;
    }
    memset(user_data, 0, sizeof(user_data));
    if (alphabet == LT_SMS_ALPHABET_GSM7) {
        size_t header_septets = udh_len > 0u ? lt_sms_header_septets(udh_len) : 0u;

        if (options->text == NULL) {
            return -EINVAL;
        }
        rc = lt_gsm7_text_to_septets(options->text, septets, sizeof(septets), &septet_count);
        if (rc != 0) {
            return rc;
        }
        if (header_septets + septet_count > 255u) {
            return -ENOSPC;
        }
        rc = lt_gsm7_pack(septets, septet_count, udh_len * 8u,
                          user_data, sizeof(user_data), &user_data_len);
        if (rc != 0) {
            return rc;
        }
        if (udh_len > 0u) {
            memcpy(user_data, udh, udh_len);
        }
        udl = (uint8_t)(header_septets + septet_count);
    } else if (alphabet == LT_SMS_ALPHABET_UCS2) {
        size_t text_len = 0u;

        if (options->text == NULL || udh_len > sizeof(user_data)) {
            return -EINVAL;
        }
        if (udh_len > 0u) {
            memcpy(user_data, udh, udh_len);
        }
        rc = lt_utf8_to_utf16be(options->text, LT_UTF_STRICT,
                                user_data + udh_len, sizeof(user_data) - udh_len,
                                &text_len, NULL);
        if (rc != 0) {
            return rc;
        }
        user_data_len = udh_len + text_len;
        if (user_data_len > 255u) {
            return -ENOSPC;
        }
        udl = (uint8_t)user_data_len;
    } else if (alphabet == LT_SMS_ALPHABET_8BIT) {
        if (options->data == NULL && options->text == NULL) {
            return -EINVAL;
        }
        if (udh_len > 0u) {
            memcpy(user_data, udh, udh_len);
        }
        if (options->data != NULL) {
            if (udh_len + options->data_len > sizeof(user_data)) {
                return -ENOSPC;
            }
            memcpy(user_data + udh_len, options->data, options->data_len);
            user_data_len = udh_len + options->data_len;
        } else {
            size_t text_len = strlen(options->text);
            if (udh_len + text_len > sizeof(user_data)) {
                return -ENOSPC;
            }
            memcpy(user_data + udh_len, options->text, text_len);
            user_data_len = udh_len + text_len;
        }
        if (user_data_len > 255u) {
            return -ENOSPC;
        }
        udl = (uint8_t)user_data_len;
    } else {
        return -EINVAL;
    }
    if (user_data_len > LT_SMS_USER_DATA_OCTETS ||
        smsc_len + 8u + addr_bytes + user_data_len > out_size) {
        return -ENOSPC;
    }
    memcpy(out_pdu + pos, smsc, smsc_len);
    pos += smsc_len;
    *out_tpdu_len = 0u;
    out_pdu[pos++] = first_octet;
    out_pdu[pos++] = 0x00u;
    out_pdu[pos++] = addr_digits;
    out_pdu[pos++] = toa;
    memcpy(out_pdu + pos, addr, addr_bytes);
    pos += addr_bytes;
    out_pdu[pos++] = 0x00u;
    out_pdu[pos++] = lt_sms_alphabet_dcs(alphabet);
    out_pdu[pos++] = udl;
    memcpy(out_pdu + pos, user_data, user_data_len);
    pos += user_data_len;
    *out_pdu_len = pos;
    *out_tpdu_len = pos - smsc_len;
    return 0;
}

int lt_sms_append_message_json(const lt_sms_message_t *msg, lt_buf_t *out)
{
    char ud_hex[LT_SMS_MAX_UD * 2u + 1u];
    int rc;

    if (msg == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_hex_encode(msg->user_data, msg->user_data_bytes, true, ud_hex, sizeof(ud_hex));
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "type", lt_sms_type_name(msg->type), false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "alphabet", lt_sms_alphabet_name(msg->alphabet), true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "smsc", msg->smsc, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "sender", msg->sender, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "recipient", msg->recipient, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "timestamp", msg->timestamp, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "first_octet", msg->first_octet, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "pid", msg->pid, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "dcs", msg->dcs, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "user_data_len", msg->user_data_len, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "udhi", msg->udhi, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "user_data_hex", ud_hex, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "text", msg->text, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"concat\":{");
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "present", msg->concat.present, false);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "ref16", msg->concat.ref16, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "ref", msg->concat.ref, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "total", msg->concat.total, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "seq", msg->concat.seq, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}}");
    return rc;
}

int lt_sms_segment_text(const char *text, lt_sms_alphabet_t preferred,
                        lt_sms_alphabet_t *out_alphabet, size_t *out_units,
                        size_t *out_segments, size_t *out_single_limit,
                        size_t *out_concat_limit)
{
    lt_sms_alphabet_t alphabet = preferred;
    size_t units = 0u;
    size_t single_limit;
    size_t concat_limit;

    if (text == NULL || out_alphabet == NULL || out_units == NULL ||
        out_segments == NULL || out_single_limit == NULL || out_concat_limit == NULL) {
        return -EINVAL;
    }
    if (alphabet == LT_SMS_ALPHABET_UNKNOWN) {
        alphabet = lt_gsm7_can_encode(text, &units) == 0 ? LT_SMS_ALPHABET_GSM7 : LT_SMS_ALPHABET_UCS2;
    }
    if (alphabet == LT_SMS_ALPHABET_GSM7) {
        int rc = lt_gsm7_can_encode(text, &units);
        if (rc != 0) {
            return rc;
        }
        single_limit = 160u;
        concat_limit = 153u;
    } else if (alphabet == LT_SMS_ALPHABET_UCS2) {
        int rc = lt_utf8_count_utf16_units(text, LT_UTF_STRICT, &units);
        if (rc != 0) {
            return rc;
        }
        single_limit = 70u;
        concat_limit = 67u;
    } else if (alphabet == LT_SMS_ALPHABET_8BIT) {
        units = strlen(text);
        single_limit = 140u;
        concat_limit = 134u;
    } else {
        return -EINVAL;
    }
    *out_alphabet = alphabet;
    *out_units = units;
    *out_single_limit = single_limit;
    *out_concat_limit = concat_limit;
    if (units == 0u) {
        *out_segments = 0u;
    } else if (units <= single_limit) {
        *out_segments = 1u;
    } else {
        *out_segments = (units + concat_limit - 1u) / concat_limit;
    }
    return 0;
}
