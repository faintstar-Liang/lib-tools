#include <tools/packet.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    static const unsigned char ipv4_tcp[] = {
        0x00,0x11,0x22,0x33,0x44,0x55, 0x66,0x77,0x88,0x99,0xaa,0xbb, 0x08,0x00,
        0x45,0x00,0x00,0x28,0x00,0x00,0x00,0x00,0x40,0x06,0x00,0x00,
        192,168,1,10, 192,168,1,1,
        0x30,0x39,0x00,0x50,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x50,0x02,0x00,0x00,0x00,0x00,0x00,0x00
    };
    static const unsigned char arp[] = {
        0xff,0xff,0xff,0xff,0xff,0xff, 0x66,0x77,0x88,0x99,0xaa,0xbb, 0x08,0x06,
        0,1,8,0,6,4,0,1
    };
    lt_packet_info_t info;
    lt_packet_sample_t sample;

    CHECK(lt_packet_classify(ipv4_tcp, sizeof(ipv4_tcp), &info) == 0);
    CHECK(info.l3 == LT_PACKET_L3_IPV4);
    CHECK(info.l4 == LT_PACKET_L4_TCP);
    CHECK(info.src_port == 12345u && info.dst_port == 80u);
    CHECK(strcmp(info.src, "192.168.1.10") == 0);
    CHECK(strcmp(info.dst, "192.168.1.1") == 0);
    CHECK(strcmp(lt_packet_l4_name(info.l4), "tcp") == 0);
    CHECK(lt_packet_classify(arp, sizeof(arp), &info) == 0);
    CHECK(info.l3 == LT_PACKET_L3_ARP);
    CHECK(info.l4 == LT_PACKET_L4_UNKNOWN);
    lt_packet_sample_init(&sample);
    CHECK(sample.available == 1);
    CHECK(lt_packet_classify(ipv4_tcp, sizeof(ipv4_tcp), &info) == 0);
    CHECK(lt_packet_sample_add(&sample, &info) == 0);
    CHECK(lt_packet_sample_add(&sample, &info) == 0);
    CHECK(sample.packets == 2u);
    CHECK(sample.l3_counts[LT_PACKET_L3_IPV4] == 2u);
    CHECK(sample.l4_counts[LT_PACKET_L4_TCP] == 2u);
    CHECK(sample.talker_count == 1u);
    CHECK(sample.ports[0].packets == 2u);
    CHECK(strcmp(sample.ports[0].key, "tcp/80") == 0);
    return 0;
}
