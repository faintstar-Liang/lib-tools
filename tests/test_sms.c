#include <tools/hex.h>
#include <tools/sms.h>

#include <errno.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    unsigned char pdu[LT_SMS_MAX_PDU];
    unsigned char out[LT_SMS_MAX_PDU];
    char hex[LT_SMS_MAX_PDU * 2u + 1u];
    size_t len = 0u;
    size_t out_len = 0u;
    size_t tpdu_len = 0u;
    lt_sms_message_t msg;
    lt_sms_submit_options_t options;
    lt_sms_alphabet_t alphabet;
    size_t units;
    size_t segments;
    size_t single_limit;
    size_t concat_limit;

    CHECK(lt_hex_decode("07919761989900F0040B919761556321F600009190917173140005E8329BFD06",
                        pdu, sizeof(pdu), &len) == 0);
    CHECK(lt_sms_decode_pdu(pdu, len, &msg) == 0);
    CHECK(msg.type == LT_SMS_TYPE_DELIVER);
    CHECK(strcmp(msg.smsc, "+79168999000") == 0);
    CHECK(strcmp(msg.sender, "+79165536126") == 0);
    CHECK(strcmp(msg.text, "hello") == 0);
    CHECK(msg.alphabet == LT_SMS_ALPHABET_GSM7);

    memset(&options, 0, sizeof(options));
    options.to = "+1234567890";
    options.text = "hello";
    options.alphabet = LT_SMS_ALPHABET_GSM7;
    CHECK(lt_sms_encode_submit(&options, out, sizeof(out), &out_len, &tpdu_len) == 0);
    CHECK(tpdu_len == out_len - 1u);
    CHECK(lt_sms_decode_pdu(out, out_len, &msg) == 0);
    CHECK(msg.type == LT_SMS_TYPE_SUBMIT);
    CHECK(strcmp(msg.recipient, "+1234567890") == 0);
    CHECK(strcmp(msg.text, "hello") == 0);
    CHECK(lt_hex_encode(out, out_len, true, hex, sizeof(hex)) == 0);
    CHECK(strstr(hex, "0A912143658709") != NULL);

    memset(&options, 0, sizeof(options));
    options.to = "+1234567890";
    options.text = "你好";
    options.alphabet = LT_SMS_ALPHABET_UNKNOWN;
    CHECK(lt_sms_encode_submit(&options, out, sizeof(out), &out_len, &tpdu_len) == 0);
    CHECK(lt_sms_decode_pdu(out, out_len, &msg) == 0);
    CHECK(msg.alphabet == LT_SMS_ALPHABET_UCS2);
    CHECK(strcmp(msg.text, "你好") == 0);

    CHECK(lt_sms_segment_text("hello", LT_SMS_ALPHABET_UNKNOWN, &alphabet, &units,
                              &segments, &single_limit, &concat_limit) == 0);
    CHECK(alphabet == LT_SMS_ALPHABET_GSM7);
    CHECK(units == 5u && segments == 1u && single_limit == 160u && concat_limit == 153u);
    CHECK(lt_sms_segment_text("你好", LT_SMS_ALPHABET_UNKNOWN, &alphabet, &units,
                              &segments, &single_limit, &concat_limit) == 0);
    CHECK(alphabet == LT_SMS_ALPHABET_UCS2);
    CHECK(units == 2u && segments == 1u && single_limit == 70u && concat_limit == 67u);
    return 0;
}
