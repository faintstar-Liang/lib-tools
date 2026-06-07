#include <tools/addr.h>

#include <string.h>

#define CHECK(expr) do { if (!(expr)) return 1; } while (0)

int main(void)
{
    lt_addr_hostport_t hp;
    lt_addr_port_list_t ports;
    lt_addr_cidr_t cidr;
    char text[128];

    CHECK(lt_addr_parse_hostport("example.com:443", 80u, &hp) == 0);
    CHECK(strcmp(hp.host, "example.com") == 0);
    CHECK(hp.port == 443u);
    CHECK(lt_addr_parse_hostport("[2001:db8::1]:8443", 80u, &hp) == 0);
    CHECK(strcmp(hp.host, "2001:db8::1") == 0);
    CHECK(hp.port == 8443u);
    CHECK(lt_addr_parse_ports("22,80,443,8000-8002,80", &ports) == 0);
    CHECK(ports.count == 6u);
    CHECK(ports.ports[0] == 22u);
    CHECK(ports.ports[5] == 8002u);
    CHECK(lt_addr_parse_ports("0", &ports) == -22);
    CHECK(lt_addr_parse_cidr("192.0.2.0/30", &cidr) == 0);
    CHECK(lt_addr_cidr_next(&cidr, text, sizeof(text)) == 0);
    CHECK(strcmp(text, "192.0.2.0") == 0);
    CHECK(lt_addr_cidr_next(&cidr, text, sizeof(text)) == 0);
    CHECK(strcmp(text, "192.0.2.1") == 0);
    CHECK(lt_addr_reverse_name("192.0.2.1", text, sizeof(text)) == 0);
    CHECK(strcmp(text, "1.2.0.192.in-addr.arpa") == 0);
    CHECK(lt_addr_is_private("10.1.2.3"));
    CHECK(!lt_addr_is_private("203.0.113.10"));
    return 0;
}
