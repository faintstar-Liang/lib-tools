#ifndef LT_DNS_H
#define LT_DNS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_DNS_NAME_LEN 256
#define LT_DNS_DATA_LEN 512
#define LT_DNS_MAX_RECORDS 32
#define LT_DNS_MAX_MESSAGE 4096

#define LT_DNS_CLASS_IN 1

enum {
    LT_DNS_A = 1,
    LT_DNS_NS = 2,
    LT_DNS_CNAME = 5,
    LT_DNS_SOA = 6,
    LT_DNS_PTR = 12,
    LT_DNS_MX = 15,
    LT_DNS_TXT = 16,
    LT_DNS_AAAA = 28,
    LT_DNS_SRV = 33
};

typedef struct lt_dns_record {
    char name[LT_DNS_NAME_LEN];
    uint16_t type;
    uint16_t class_id;
    uint32_t ttl;
    char data[LT_DNS_DATA_LEN];
} lt_dns_record_t;

typedef struct lt_dns_message {
    uint16_t id;
    uint16_t flags;
    int rcode;
    lt_dns_record_t answers[LT_DNS_MAX_RECORDS];
    size_t answer_count;
} lt_dns_message_t;

typedef struct lt_dns_question {
    uint16_t id;
    uint16_t flags;
    char name[LT_DNS_NAME_LEN];
    uint16_t type;
    uint16_t class_id;
    bool recursion_desired;
} lt_dns_question_t;

LT_API const char *lt_dns_type_name(uint16_t type);
LT_API uint16_t lt_dns_type_from_name(const char *name);
LT_API int lt_dns_build_query(const char *name, uint16_t type, uint16_t id,
                              unsigned char *out, size_t out_size, size_t *out_len);
LT_API int lt_dns_parse_question(const unsigned char *data, size_t len,
                                 lt_dns_question_t *out_question);
LT_API int lt_dns_build_response(const unsigned char *query, size_t query_len, int rcode,
                                 const char *addr4, const char *addr6, uint32_t ttl,
                                 unsigned char *out, size_t out_size, size_t *out_len);
LT_API int lt_dns_parse_message(const unsigned char *data, size_t len, lt_dns_message_t *out);
LT_API int lt_dns_exchange(const char *server, const unsigned char *query, size_t query_len,
                           uint32_t timeout_ms, bool tcp, unsigned char *response,
                           size_t response_size, size_t *response_len);
LT_API int lt_dns_query(const char *server, const char *name, uint16_t type,
                        uint32_t timeout_ms, bool tcp, lt_dns_message_t *out);

#ifdef __cplusplus
}
#endif

#endif
