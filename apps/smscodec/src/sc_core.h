#ifndef SC_CORE_H
#define SC_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/sms.h>

#define SC_VERSION "0.1.0"
#define SC_MAX_INPUT_HEX 2048u
#define SC_MAX_TEXT 2048u

typedef struct sc_submit_request {
    char to[LT_SMS_MAX_ADDR];
    char smsc[LT_SMS_MAX_ADDR];
    char text[SC_MAX_TEXT];
    lt_sms_alphabet_t alphabet;
    bool status_report;
    lt_sms_concat_t concat;
} sc_submit_request_t;

int sc_decode_pdu_json(const char *hex, lt_buf_t *out);
int sc_encode_submit_json(const sc_submit_request_t *request, lt_buf_t *out);
int sc_encode_text_json(const char *text, lt_sms_alphabet_t alphabet, lt_buf_t *out);
int sc_segment_json(const char *text, lt_sms_alphabet_t alphabet, lt_buf_t *out);
int sc_at_cmgs_json(const sc_submit_request_t *request, lt_buf_t *out);
int sc_capabilities_json(lt_buf_t *out);
int sc_health_json(lt_buf_t *out);
lt_sms_alphabet_t sc_parse_alphabet(const char *text);

#endif
