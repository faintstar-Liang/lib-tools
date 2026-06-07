#include "sc_core.h"

#include <tools/gsm7.h>
#include <tools/hex.h>
#include <tools/json.h>
#include <tools/utf.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static int sc_append_key_hex(lt_buf_t *out, const char *key, const unsigned char *data,
                             size_t len, bool comma)
{
    char hex[LT_SMS_MAX_PDU * 2u + 1u];
    int rc;

    if (len > LT_SMS_MAX_PDU) {
        return -ENOSPC;
    }
    rc = lt_hex_encode(data, len, true, hex, sizeof(hex));
    rc = rc != 0 ? rc : lt_json_append_key_string(out, key, hex, comma);
    return rc;
}

lt_sms_alphabet_t sc_parse_alphabet(const char *text)
{
    if (text == NULL || text[0] == '\0' || strcmp(text, "auto") == 0) {
        return LT_SMS_ALPHABET_UNKNOWN;
    }
    if (strcmp(text, "gsm7") == 0 || strcmp(text, "7bit") == 0) {
        return LT_SMS_ALPHABET_GSM7;
    }
    if (strcmp(text, "ucs2") == 0 || strcmp(text, "utf16") == 0 || strcmp(text, "utf-16be") == 0) {
        return LT_SMS_ALPHABET_UCS2;
    }
    if (strcmp(text, "8bit") == 0 || strcmp(text, "binary") == 0) {
        return LT_SMS_ALPHABET_8BIT;
    }
    return LT_SMS_ALPHABET_UNKNOWN;
}

int sc_decode_pdu_json(const char *hex, lt_buf_t *out)
{
    unsigned char pdu[LT_SMS_MAX_PDU];
    lt_sms_message_t msg;
    size_t len = 0u;
    int rc;

    if (hex == NULL || out == NULL || strlen(hex) > SC_MAX_INPUT_HEX) {
        return -EINVAL;
    }
    rc = lt_hex_decode(hex, pdu, sizeof(pdu), &len);
    rc = rc != 0 ? rc : lt_sms_decode_pdu(pdu, len, &msg);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(out, "{\"ok\":true,\"pdu_hex\":");
    rc = rc != 0 ? rc : lt_json_append_string(out, hex);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"message\":");
    rc = rc != 0 ? rc : lt_sms_append_message_json(&msg, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int sc_encode_submit_json(const sc_submit_request_t *request, lt_buf_t *out)
{
    lt_sms_submit_options_t options;
    unsigned char pdu[LT_SMS_MAX_PDU];
    size_t pdu_len = 0u;
    size_t tpdu_len = 0u;
    int rc;

    if (request == NULL || out == NULL || request->to[0] == '\0' || request->text[0] == '\0') {
        return -EINVAL;
    }
    memset(&options, 0, sizeof(options));
    options.to = request->to;
    options.smsc = request->smsc[0] == '\0' ? NULL : request->smsc;
    options.text = request->text;
    options.alphabet = request->alphabet;
    options.request_status_report = request->status_report;
    options.concat = request->concat;
    rc = lt_sms_encode_submit(&options, pdu, sizeof(pdu), &pdu_len, &tpdu_len);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(out, "{\"ok\":true");
    rc = rc != 0 ? rc : sc_append_key_hex(out, "pdu_hex", pdu, pdu_len, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "pdu_bytes", (int64_t)pdu_len, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "tpdu_length", (int64_t)tpdu_len, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "cmgf", "AT+CMGF=0", true);
    rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"cmgs\":\"AT+CMGS=%llu\"",
                                       (unsigned long long)tpdu_len);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int sc_encode_text_json(const char *text, lt_sms_alphabet_t alphabet, lt_buf_t *out)
{
    unsigned char bytes[LT_SMS_MAX_TEXT];
    unsigned char septets[LT_SMS_MAX_TEXT];
    size_t len = 0u;
    size_t units = 0u;
    lt_sms_alphabet_t chosen = alphabet;
    int rc;

    if (text == NULL || out == NULL || strlen(text) > SC_MAX_TEXT) {
        return -EINVAL;
    }
    if (chosen == LT_SMS_ALPHABET_UNKNOWN) {
        chosen = lt_gsm7_can_encode(text, &units) == 0 ? LT_SMS_ALPHABET_GSM7 : LT_SMS_ALPHABET_UCS2;
    }
    if (chosen == LT_SMS_ALPHABET_GSM7) {
        rc = lt_gsm7_text_to_septets(text, septets, sizeof(septets), &units);
        rc = rc != 0 ? rc : lt_gsm7_pack(septets, units, 0u, bytes, sizeof(bytes), &len);
    } else if (chosen == LT_SMS_ALPHABET_UCS2) {
        rc = lt_utf8_to_utf16be(text, LT_UTF_STRICT, bytes, sizeof(bytes), &len, &units);
    } else if (chosen == LT_SMS_ALPHABET_8BIT) {
        len = strlen(text);
        if (len > sizeof(bytes)) {
            return -ENOSPC;
        }
        memcpy(bytes, text, len);
        units = len;
        rc = 0;
    } else {
        return -EINVAL;
    }
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(out, "{\"ok\":true");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "alphabet", lt_sms_alphabet_name(chosen), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "units", (int64_t)units, true);
    rc = rc != 0 ? rc : sc_append_key_hex(out, "data_hex", bytes, len, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "bytes", (int64_t)len, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int sc_segment_json(const char *text, lt_sms_alphabet_t alphabet, lt_buf_t *out)
{
    lt_sms_alphabet_t chosen;
    size_t units;
    size_t segments;
    size_t single_limit;
    size_t concat_limit;
    int rc;

    if (text == NULL || out == NULL || strlen(text) > SC_MAX_TEXT) {
        return -EINVAL;
    }
    rc = lt_sms_segment_text(text, alphabet, &chosen, &units, &segments, &single_limit, &concat_limit);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(out, "{\"ok\":true");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "alphabet", lt_sms_alphabet_name(chosen), true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "units", (int64_t)units, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "segments", (int64_t)segments, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "single_limit", (int64_t)single_limit, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "concat_limit", (int64_t)concat_limit, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int sc_at_cmgs_json(const sc_submit_request_t *request, lt_buf_t *out)
{
    lt_buf_t *encoded = NULL;
    int rc;

    if (request == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_new(4096u, &encoded);
    if (rc != 0) {
        return rc;
    }
    rc = sc_encode_submit_json(request, encoded);
    if (rc == 0) {
        char pdu_hex[LT_SMS_MAX_PDU * 2u + 1u];
        char cmgs[64];
        (void)lt_json_get_string(lt_buf_data(encoded), "pdu_hex", pdu_hex, sizeof(pdu_hex));
        (void)lt_json_get_string(lt_buf_data(encoded), "cmgs", cmgs, sizeof(cmgs));
        rc = lt_buf_append_cstr(out, "{\"ok\":true");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "step1", "AT+CMGF=0", true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "step2", cmgs, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "pdu_hex", pdu_hex, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "terminator", "Ctrl-Z", true);
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    }
    lt_buf_free(encoded);
    return rc;
}

int sc_capabilities_json(lt_buf_t *out)
{
    if (out == NULL) {
        return -EINVAL;
    }
    return lt_buf_append_cstr(out,
        "{\"name\":\"smscodec\",\"capabilities\":["
        "\"pdu-decode\",\"submit-encode\",\"gsm7\",\"ucs2\",\"utf16be\","
        "\"8bit\",\"udh-concat\",\"segment-estimate\",\"at-cmgs-helper\",\"web-ui\"]}");
}

int sc_health_json(lt_buf_t *out)
{
    int rc;

    if (out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", "smscodec", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "version", SC_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "ok", true, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}
