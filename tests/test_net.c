#include <tools/net.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

#ifdef __linux__
int main(void)
{
    static const char dev[] =
        "Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
        "  eth0: 1000 10 1 2 3 4 5 6 2000 20 7 8 9 10 11 12\n"
        "    lo: 300 3 0 0 0 0 0 0 400 4 0 0 0 0 0 0\n";
    static const char snmp[] =
        "Ip: InReceives InDiscards OutRequests OutDiscards\n"
        "Ip: 100 2 200 3\n"
        "Tcp: ActiveOpens PassiveOpens AttemptFails EstabResets CurrEstab InSegs OutSegs RetransSegs\n"
        "Tcp: 1 2 3 4 5 1000 2000 9\n"
        "Udp: InDatagrams NoPorts InErrors OutDatagrams\n"
        "Udp: 10 11 12 13\n";
    static const char sockstat[] =
        "sockets: used 9\n"
        "TCP: inuse 3 orphan 1 tw 2 alloc 8 mem 0\n"
        "UDP: inuse 4 mem 0\n"
        "RAW: inuse 1\n"
        "FRAG: inuse 2 memory 64\n";
    static const char softnet[] =
        "0000000a 00000002 00000003 00000000\n"
        "00000001 00000004 00000005 00000000\n";
    static const char nfct[] =
        "ipv4 2 tcp 6 431999 ESTABLISHED src=1.1.1.1 dst=2.2.2.2\n"
        "ipv4 2 udp 17 29 src=1.1.1.1 dst=2.2.2.2\n"
        "ipv4 2 icmp 1 29 src=1.1.1.1 dst=2.2.2.2\n";
    lt_net_snapshot_t snap;
    lt_net_proto_counters_t proto;
    lt_net_sockstat_t sock;
    lt_net_softnet_t soft;
    lt_net_conntrack_t ct;

    lt_net_snapshot_init(&snap);
    CHECK(lt_net_parse_proc_net_dev(dev, &snap) == 0);
    CHECK(snap.interface_count == 2u);
    CHECK(strcmp(snap.interfaces[0].name, "eth0") == 0);
    CHECK(snap.interfaces[0].stats.rx_bytes == 1000u);
    CHECK(snap.interfaces[0].stats.tx_carrier == 11u);

    memset(&proto, 0, sizeof(proto));
    CHECK(lt_net_parse_snmp(snmp, &proto) == 0);
    CHECK(proto.ip_in_receives == 100u);
    CHECK(proto.tcp_curr_estab == 5u);
    CHECK(proto.tcp_retrans_segs == 9u);
    CHECK(proto.udp_in_errors == 12u);

    CHECK(lt_net_parse_sockstat(sockstat, &sock) == 0);
    CHECK(sock.sockets_used == 9u);
    CHECK(sock.tcp_inuse == 3u && sock.udp_inuse == 4u);
    CHECK(lt_net_parse_softnet_stat(softnet, &soft) == 0);
    CHECK(soft.processed == 11u && soft.dropped == 6u && soft.squeezed == 8u);
    CHECK(lt_net_parse_conntrack_count("12\n", "100\n", &ct) == 0);
    CHECK(ct.available && ct.count == 12u && ct.max == 100u);
    CHECK(lt_net_parse_nf_conntrack(nfct, &ct) == 0);
    CHECK(ct.tcp == 1u && ct.udp == 1u && ct.icmp == 1u);
    CHECK(lt_net_parse_conntrack_count(NULL, "1", &ct) == -ENOTSUP);
    return 0;
}
#else
/* Linux /proc, netlink, and nft ABIs are unavailable off Linux; the
 * collector APIs return -ENOTSUP. Skip the fixture tests (77 = CTest SKIP). */
int main(void)
{
    return 77;
}
#endif
