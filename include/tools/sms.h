#ifndef LT_SMS_H
#define LT_SMS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_SMS_MAX_PDU 512u
#define LT_SMS_MAX_TEXT 1024u
#define LT_SMS_MAX_ADDR 64u
#define LT_SMS_MAX_UD 160u

typedef enum lt_sms_type {
    LT_SMS_TYPE_UNKNOWN = 0,
    LT_SMS_TYPE_DELIVER = 1,
    LT_SMS_TYPE_SUBMIT = 2
} lt_sms_type_t;

typedef enum lt_sms_alphabet {
    LT_SMS_ALPHABET_UNKNOWN = 0,
    LT_SMS_ALPHABET_GSM7 = 1,
    LT_SMS_ALPHABET_8BIT = 2,
    LT_SMS_ALPHABET_UCS2 = 3
} lt_sms_alphabet_t;

typedef struct lt_sms_concat {
    bool present;
    bool ref16;
    uint16_t ref;
    uint8_t total;
    uint8_t seq;
} lt_sms_concat_t;

typedef struct lt_sms_message {
    lt_sms_type_t type;
    lt_sms_alphabet_t alphabet;
    char smsc[LT_SMS_MAX_ADDR];
    char sender[LT_SMS_MAX_ADDR];
    char recipient[LT_SMS_MAX_ADDR];
    char timestamp[40];
    uint8_t first_octet;
    uint8_t pid;
    uint8_t dcs;
    uint8_t user_data_len;
    bool udhi;
    lt_sms_concat_t concat;
    unsigned char user_data[LT_SMS_MAX_UD];
    size_t user_data_bytes;
    char text[LT_SMS_MAX_TEXT];
} lt_sms_message_t;

typedef struct lt_sms_submit_options {
    const char *smsc;
    const char *to;
    const char *text;
    const unsigned char *data;
    size_t data_len;
    lt_sms_alphabet_t alphabet;
    bool request_status_report;
    lt_sms_concat_t concat;
} lt_sms_submit_options_t;

LT_API const char *lt_sms_type_name(lt_sms_type_t type);
LT_API const char *lt_sms_alphabet_name(lt_sms_alphabet_t alphabet);
LT_API lt_sms_alphabet_t lt_sms_dcs_alphabet(uint8_t dcs);
LT_API uint8_t lt_sms_alphabet_dcs(lt_sms_alphabet_t alphabet);
LT_API int lt_sms_decode_pdu(const unsigned char *pdu, size_t pdu_len, lt_sms_message_t *out_msg);
LT_API int lt_sms_encode_submit(const lt_sms_submit_options_t *options,
                                unsigned char *out_pdu, size_t out_size,
                                size_t *out_pdu_len, size_t *out_tpdu_len);
LT_API int lt_sms_append_message_json(const lt_sms_message_t *msg, lt_buf_t *out);
LT_API int lt_sms_segment_text(const char *text, lt_sms_alphabet_t preferred,
                               lt_sms_alphabet_t *out_alphabet, size_t *out_units,
                               size_t *out_segments, size_t *out_single_limit,
                               size_t *out_concat_limit);

#ifdef __cplusplus
}
#endif

#endif
