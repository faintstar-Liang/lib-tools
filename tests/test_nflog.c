#include <tools/nflog.h>

#include <stdio.h>

#ifdef __linux__
#include <arpa/inet.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netfilter/nfnetlink_log.h>
#include <linux/netlink.h>
#include <string.h>

#ifndef NFNL_SUBSYS_ULOG
#define NFNL_SUBSYS_ULOG 4
#endif

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static size_t align4(size_t len)
{
    return (len + 3u) & ~3u;
}

static void add_attr(unsigned char *buf, size_t *offset, uint16_t type, const void *data, size_t len)
{
    struct nlattr *attr = (struct nlattr *)(buf + *offset);

    attr->nla_type = type;
    attr->nla_len = (uint16_t)(sizeof(*attr) + len);
    memcpy(buf + *offset + sizeof(*attr), data, len);
    *offset += align4(attr->nla_len);
}

int main(void)
{
    static const unsigned char ipv4_tcp[] = {
        0x45,0x00,0x00,0x28,0x00,0x00,0x00,0x00,0x40,0x06,0x00,0x00,
        192,0,2,10, 198,51,100,20,
        0x30,0x39,0x00,0x50,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
        0x50,0x02,0x00,0x00,0x00,0x00,0x00,0x00
    };
    unsigned char msg[512];
    struct nlmsghdr *nlh = (struct nlmsghdr *)msg;
    struct nfgenmsg *nfg = (struct nfgenmsg *)(msg + sizeof(*nlh));
    struct nfulnl_msg_packet_hdr packet_hdr;
    uint32_t ifindex = htonl(2u);
    const char prefix[] = "netaudit:forward:pre";
    lt_nflog_packet_t packet;
    size_t offset;

    memset(msg, 0, sizeof(msg));
    nlh->nlmsg_type = (uint16_t)((NFNL_SUBSYS_ULOG << 8) | NFULNL_MSG_PACKET);
    nfg->nfgen_family = AF_INET;
    nfg->version = NFNETLINK_V0;
    nfg->res_id = htons(240u);
    offset = sizeof(*nlh) + sizeof(*nfg);

    memset(&packet_hdr, 0, sizeof(packet_hdr));
    packet_hdr.hw_protocol = htons(0x0800u);
    packet_hdr.hook = 2u;
    add_attr(msg, &offset, NFULA_PACKET_HDR, &packet_hdr, sizeof(packet_hdr));
    add_attr(msg, &offset, NFULA_IFINDEX_INDEV, &ifindex, sizeof(ifindex));
    add_attr(msg, &offset, NFULA_PREFIX, prefix, sizeof(prefix));
    add_attr(msg, &offset, NFULA_PAYLOAD, ipv4_tcp, sizeof(ipv4_tcp));
    nlh->nlmsg_len = (uint32_t)offset;

    CHECK(lt_nflog_hook_from_prefix(prefix) == LT_PACKET_HOOK_FORWARD);
    CHECK(lt_nflog_stage_from_prefix(prefix) == LT_PACKET_STAGE_PRE);
    CHECK(lt_nflog_parse_message(msg, offset, &packet) == 0);
    CHECK(packet.group == 240u);
    CHECK(packet.hook == LT_PACKET_HOOK_FORWARD);
    CHECK(packet.stage == LT_PACKET_STAGE_PRE);
    CHECK(packet.payload_len == sizeof(ipv4_tcp));
    CHECK(packet.info.l3 == LT_PACKET_L3_IPV4);
    CHECK(packet.info.l4 == LT_PACKET_L4_TCP);
    CHECK(packet.info.dst_port == 80u);
    CHECK(strcmp(packet.info.src, "192.0.2.10") == 0);
    CHECK(strcmp(packet.info.dst, "198.51.100.20") == 0);
    return 0;
}
#else
/* NFLOG/netlink ABI is Linux-only; off Linux the parse path returns
 * -ENOTSUP. Skip the live netlink framing test (77 = CTest SKIP). */
int main(void)
{
    return 77;
}
#endif
