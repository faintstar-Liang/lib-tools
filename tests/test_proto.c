#include <tools/packet.h>
#include <tools/proto.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static void fill_udp_packet(lt_packet_info_t *packet, size_t payload_offset, size_t payload_len)
{
    memset(packet, 0, sizeof(*packet));
    packet->l4 = LT_PACKET_L4_UDP;
    packet->src_port = 53000u;
    packet->dst_port = 53u;
    packet->payload_offset = payload_offset;
    packet->payload_len = payload_len;
}

static void fill_tcp_packet(lt_packet_info_t *packet, uint16_t dst, size_t payload_offset, size_t payload_len)
{
    memset(packet, 0, sizeof(*packet));
    packet->l4 = LT_PACKET_L4_TCP;
    packet->src_port = 40000u;
    packet->dst_port = dst;
    packet->payload_offset = payload_offset;
    packet->payload_len = payload_len;
}

int main(void)
{
    static const unsigned char dns[] = {
        0x12,0x34,0x01,0x00,0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00,
        0x07,'e','x','a','m','p','l','e',0x03,'c','o','m',0x00,0x00,0x01,0x00,0x01
    };
    static const unsigned char http[] =
        "GET /admin HTTP/1.1\r\nHost: router.local\r\n\r\n";
    static const unsigned char tls[] = {
        0x16,0x03,0x01,0x00,0x43,0x01,0x00,0x00,0x3f,0x03,0x03,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0x00,0x00,0x02,0x13,0x01,0x01,0x00,0x00,0x16,
        0x00,0x00,0x00,0x10,0x00,0x0e,0x00,0x00,0x0b,'e','x','a','m','p','l','e','.','c','o','m',
        0x00,0x10,0x00,0x02,0x00,0x00
    };
    lt_packet_info_t packet;
    lt_proto_info_t info;

    fill_udp_packet(&packet, 0u, sizeof(dns));
    CHECK(lt_proto_parse(&packet, dns, sizeof(dns), &info) == 0);
    CHECK(info.kind == LT_PROTO_KIND_DNS);
    CHECK(strcmp(info.dns_name, "example.com") == 0);
    CHECK(strcmp(info.dns_type, "A") == 0);

    fill_tcp_packet(&packet, 80u, 0u, strlen((const char *)http));
    CHECK(lt_proto_parse(&packet, http, strlen((const char *)http), &info) == 0);
    CHECK(info.kind == LT_PROTO_KIND_HTTP);
    CHECK(strcmp(info.http_method, "GET") == 0);
    CHECK(strcmp(info.http_host, "router.local") == 0);

    fill_tcp_packet(&packet, 443u, 0u, sizeof(tls));
    CHECK(lt_proto_parse(&packet, tls, sizeof(tls), &info) == 0);
    CHECK(info.kind == LT_PROTO_KIND_TLS);
    CHECK(strcmp(info.tls_sni, "example.com") == 0);
    CHECK(strstr(info.summary, "client_hello") != NULL);
    return 0;
}
