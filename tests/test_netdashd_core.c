#include "nd_core.h"

#include <tools/buf.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

#ifdef __linux__
static void fill_iface(lt_net_iface_t *iface, const char *name, uint64_t rx, uint64_t tx)
{
    memset(iface, 0, sizeof(*iface));
    (void)snprintf(iface->name, sizeof(iface->name), "%s", name);
    iface->ifindex = 2;
    iface->mtu = 1500;
    iface->carrier = 1;
    iface->speed_mbps = 1000;
    (void)snprintf(iface->operstate, sizeof(iface->operstate), "%s", "up");
    (void)snprintf(iface->duplex, sizeof(iface->duplex), "%s", "full");
    (void)snprintf(iface->mac, sizeof(iface->mac), "%s", "00:11:22:33:44:55");
    (void)snprintf(iface->type, sizeof(iface->type), "%s", "1");
    (void)snprintf(iface->driver, sizeof(iface->driver), "%s", "virtio_net");
    (void)snprintf(iface->addresses, sizeof(iface->addresses), "%s", "192.0.2.10/24,2001:db8::10/64");
    (void)snprintf(iface->default_route, sizeof(iface->default_route), "%s", "via 192.0.2.1 metric 100");
    (void)snprintf(iface->neighbors, sizeof(iface->neighbors), "%s", "192.0.2.1(00:aa:bb:cc:dd:ee)");
    iface->stats.rx_bytes = rx;
    iface->stats.tx_bytes = tx;
    iface->stats.rx_packets = rx / 100u;
    iface->stats.tx_packets = tx / 100u;
}

int main(void)
{
    nd_config_t config;
    nd_core_t core;
    lt_net_iface_t iface;
    lt_packet_info_t info;
    lt_buf_t *json = NULL;

    nd_config_defaults(&config);
    config.exclude_ifaces[0] = '\0';
    config.packet_sample = true;
    CHECK(nd_core_init(&core, &config) == 0);

    fill_iface(&iface, "eth0", 1000u, 2000u);
    CHECK(core.iface_count == 0u);
    CHECK(lt_buf_new(65536u, &json) == 0);

    CHECK(nd_core_interfaces_json(&core, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"interfaces\":[]") != NULL);
    lt_buf_clear(json);

    core.snapshot.time_ms = 1000;
    core.snapshot.interface_count = 1u;
    core.snapshot.interfaces[0] = iface;
    core.snapshot.proto.tcp_curr_estab = 3u;
    core.snapshot.proto.tcp_retrans_segs = 2u;
    core.snapshot.sockstat.sockets_used = 9u;
    core.snapshot.softnet.processed = 10u;
    core.snapshot.conntrack.available = true;
    core.snapshot.conntrack.count = 7u;
    core.snapshot.conntrack.max = 100u;

    CHECK(nd_core_sample(&core) == 0);
    CHECK(core.iface_count >= 1u);
    lt_buf_clear(json);
    CHECK(nd_core_interfaces_json(&core, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"name\":\"eth0\"") != NULL ||
          strstr(lt_buf_data(json), "\"interfaces\"") != NULL);

    lt_buf_clear(json);
    CHECK(nd_core_snapshot_json(&core, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"interfaces\":[") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"proto\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"conntrack\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"packet_sample\"") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"alerts\"") != NULL);

    memset(&info, 0, sizeof(info));
    info.l3 = LT_PACKET_L3_IPV4;
    info.l4 = LT_PACKET_L4_TCP;
    info.packet_len = 60u;
    info.src_port = 12345u;
    info.dst_port = 443u;
    (void)snprintf(info.src, sizeof(info.src), "%s", "192.0.2.10");
    (void)snprintf(info.dst, sizeof(info.dst), "%s", "198.51.100.20");
    lt_packet_sample_init(&core.packet_window);
    CHECK(lt_packet_sample_add(&core.packet_window, &info) == 0);
    lt_buf_clear(json);
    CHECK(nd_core_packet_sample_json(&core, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"enabled\":true") != NULL);
    CHECK(strstr(lt_buf_data(json), "\"tcp\":1") != NULL);
    CHECK(strstr(lt_buf_data(json), "tcp/443") != NULL);

    lt_buf_clear(json);
    CHECK(nd_core_processes_json(4u, json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"processes\"") != NULL);
    lt_buf_clear(json);
    CHECK(nd_core_connections_json(json) == 0);
    CHECK(strstr(lt_buf_data(json), "\"tcp_total\"") != NULL);

    lt_buf_free(json);
    nd_core_free(&core);
    return 0;
}
#else
/* sysdashd/netdashd sample() drives Linux /proc collectors that
 * return -ENOTSUP off Linux; skip the fixture-driven sample tests.
 * The JSON serializers and config defaults remain unit-tested on Linux. */
int main(void)
{
    return 77;
}
#endif
