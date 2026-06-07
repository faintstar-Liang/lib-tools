#include <tools/telnet.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    lt_telnet_t *tn = NULL;
    lt_buf_t *payload = NULL;
    lt_buf_t *reply = NULL;
    const unsigned char escaped[] = { 'a', 255u, 255u, 'b' };
    const unsigned char neg[] = { 255u, 251u, 1u, 255u, 253u, 3u, 'x' };
    const unsigned char sb1[] = { 'a', 255u, 250u, 24u, 'x' };
    const unsigned char sb2[] = { 255u, 240u, 'b' };
    const unsigned char split1[] = { 'c', 255u };
    const unsigned char split2[] = { 253u, 1u, 'd' };

    CHECK(lt_telnet_new(&tn) == 0);
    CHECK(lt_buf_new(0u, &payload) == 0);
    CHECK(lt_buf_new(0u, &reply) == 0);
    CHECK(lt_telnet_feed(tn, "hello", 5u, payload, reply) == 0);
    CHECK(lt_buf_size(payload) == 5u && memcmp(lt_buf_data(payload), "hello", 5u) == 0);
    CHECK(lt_buf_size(reply) == 0u);
    lt_buf_clear(payload);
    CHECK(lt_telnet_feed(tn, escaped, sizeof(escaped), payload, reply) == 0);
    CHECK(lt_buf_size(payload) == 3u);
    CHECK((unsigned char)lt_buf_data(payload)[1] == 255u);
    lt_buf_clear(payload);
    CHECK(lt_telnet_feed(tn, neg, sizeof(neg), payload, reply) == 0);
    CHECK(lt_buf_size(payload) == 1u && lt_buf_data(payload)[0] == 'x');
    CHECK(lt_buf_size(reply) == 6u);
    CHECK((unsigned char)lt_buf_data(reply)[0] == 255u);
    CHECK((unsigned char)lt_buf_data(reply)[1] == 253u);
    CHECK((unsigned char)lt_buf_data(reply)[2] == 1u);
    CHECK((unsigned char)lt_buf_data(reply)[4] == 251u);
    CHECK((unsigned char)lt_buf_data(reply)[5] == 3u);
    lt_buf_clear(payload);
    lt_buf_clear(reply);
    CHECK(lt_telnet_feed(tn, sb1, sizeof(sb1), payload, reply) == 0);
    CHECK(lt_buf_size(payload) == 1u && lt_buf_data(payload)[0] == 'a');
    CHECK(lt_telnet_feed(tn, sb2, sizeof(sb2), payload, reply) == 0);
    CHECK(lt_buf_size(payload) == 2u && lt_buf_data(payload)[1] == 'b');
    lt_buf_clear(payload);
    lt_buf_clear(reply);
    CHECK(lt_telnet_feed(tn, split1, sizeof(split1), payload, reply) == 0);
    CHECK(lt_buf_size(payload) == 1u);
    CHECK(lt_telnet_feed(tn, split2, sizeof(split2), payload, reply) == 0);
    CHECK(lt_buf_size(payload) == 2u && lt_buf_data(payload)[1] == 'd');
    CHECK(lt_buf_size(reply) == 3u);
    lt_buf_clear(reply);
    CHECK(lt_telnet_append_escaped(reply, escaped, sizeof(escaped)) == 0);
    CHECK(lt_buf_size(reply) == sizeof(escaped) + 2u);
    lt_buf_free(payload);
    lt_buf_free(reply);
    lt_telnet_free(tn);
    return 0;
}
