#include <tools/dns.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    unsigned char query[512];
    size_t query_len = 0u;
    static const unsigned char response[] = {
        0x12,0x34, 0x81,0x80, 0x00,0x01, 0x00,0x02, 0x00,0x00, 0x00,0x00,
        0x07,'e','x','a','m','p','l','e', 0x03,'c','o','m', 0x00,
        0x00,0x01, 0x00,0x01,
        0xc0,0x0c, 0x00,0x01, 0x00,0x01, 0x00,0x00,0x00,0x3c, 0x00,0x04,
        93,184,216,34,
        0xc0,0x0c, 0x00,0x10, 0x00,0x01, 0x00,0x00,0x00,0x3c, 0x00,0x06,
        0x05,'h','e','l','l','o'
    };
    lt_dns_message_t msg;
    lt_dns_question_t question;
    unsigned char block_response[512];
    size_t block_len = 0u;

    CHECK(strcmp(lt_dns_type_name(LT_DNS_AAAA), "AAAA") == 0);
    CHECK(lt_dns_type_from_name("srv") == LT_DNS_SRV);
    CHECK(lt_dns_type_from_name("missing") == 0u);
    CHECK(lt_dns_build_query("example.com", LT_DNS_A, 0x1234u, query, sizeof(query), &query_len) == 0);
    CHECK(query_len > 20u);
    CHECK(query[0] == 0x12 && query[1] == 0x34);
    CHECK(lt_dns_parse_question(query, query_len, &question) == 0);
    CHECK(question.id == 0x1234u);
    CHECK(strcmp(question.name, "example.com") == 0);
    CHECK(question.type == LT_DNS_A);
    CHECK(question.class_id == LT_DNS_CLASS_IN);
    CHECK(lt_dns_build_response(query, query_len, 0, "0.0.0.0", "::", 60u,
                                block_response, sizeof(block_response), &block_len) == 0);
    CHECK(lt_dns_parse_message(block_response, block_len, &msg) == 0);
    CHECK(msg.answer_count == 1u);
    CHECK(strcmp(msg.answers[0].data, "0.0.0.0") == 0);
    CHECK(lt_dns_parse_message(response, sizeof(response), &msg) == 0);
    CHECK(msg.id == 0x1234u);
    CHECK(msg.rcode == 0);
    CHECK(msg.answer_count == 2u);
    CHECK(strcmp(msg.answers[0].name, "example.com") == 0);
    CHECK(msg.answers[0].type == LT_DNS_A);
    CHECK(strcmp(msg.answers[0].data, "93.184.216.34") == 0);
    CHECK(msg.answers[1].type == LT_DNS_TXT);
    CHECK(strcmp(msg.answers[1].data, "hello") == 0);
    CHECK(lt_dns_parse_message(response, 8u, &msg) == -22);
    return 0;
}
