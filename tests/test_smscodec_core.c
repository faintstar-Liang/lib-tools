#include "sc_core.h"

#include <tools/json.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    lt_buf_t *json = NULL;
    sc_submit_request_t request;
    char value[2048];
    int64_t number = 0;

    CHECK(lt_buf_new(8192u, &json) == 0);
    CHECK(sc_decode_pdu_json("07919761989900F0040B919761556321F600009190917173140005E8329BFD06", json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"text\":\"hello\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"type\":\"deliver\"") != NULL);

    memset(&request, 0, sizeof(request));
    strcpy(request.to, "+1234567890");
    strcpy(request.text, "你好");
    request.alphabet = LT_SMS_ALPHABET_UNKNOWN;
    lt_buf_clear(json);
    CHECK(sc_encode_submit_json(&request, json) == 0);
    CHECK(lt_json_get_string(lt_buf_data(json), "pdu_hex", value, sizeof(value)) == 0);
    CHECK(strstr(lt_buf_data(json), "\"tpdu_length\"") != NULL);

    lt_buf_clear(json);
    CHECK(sc_encode_text_json("hello", LT_SMS_ALPHABET_UNKNOWN, json) == 0);
    CHECK(lt_json_get_string(lt_buf_data(json), "alphabet", value, sizeof(value)) == 0);
    CHECK(strcmp(value, "gsm7") == 0);

    lt_buf_clear(json);
    CHECK(sc_segment_json("你好", LT_SMS_ALPHABET_UNKNOWN, json) == 0);
    CHECK(lt_json_get_int64(lt_buf_data(json), "segments", &number) == 0);
    CHECK(number == 1);

    lt_buf_clear(json);
    CHECK(sc_at_cmgs_json(&request, json) == 0);
    CHECK(lt_json_get_string(lt_buf_data(json), "step1", value, sizeof(value)) == 0);
    CHECK(strcmp(value, "AT+CMGF=0") == 0);

    lt_buf_free(json);
    return 0;
}
