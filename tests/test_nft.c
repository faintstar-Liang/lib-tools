#include <tools/nft.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

#ifdef __linux__
int main(void)
{
    lt_nft_audit_options_t options;
    lt_nft_dns_redirect_options_t dns_options;
    char command[LT_NFT_COMMAND_LEN];

    lt_nft_audit_options_defaults(&options);
    options.group_base = 250u;
    options.snaplen = 256u;
    CHECK(lt_nft_audit_build_command(LT_NFT_ACTION_INSTALL, &options, command, sizeof(command)) == 0);
    CHECK(strstr(command, "add table inet netaudit") != NULL);
    CHECK(strstr(command, "hook input") != NULL);
    CHECK(strstr(command, "group 250 snaplen 256") != NULL);
    CHECK(strstr(command, "netaudit:forward:post") != NULL);
    CHECK(lt_nft_audit_build_command(LT_NFT_ACTION_REMOVE, &options, command, sizeof(command)) == 0);
    CHECK(strcmp(command, "delete table inet netaudit\n") == 0);
    CHECK(lt_nft_audit_build_command(LT_NFT_ACTION_STATUS, &options, command, sizeof(command)) == 0);
    CHECK(strcmp(command, "list table inet netaudit\n") == 0);
    CHECK(lt_nft_audit_build_command(LT_NFT_ACTION_INSTALL, &options, command, 16u) == -ENOSPC);
    lt_nft_dns_redirect_options_defaults(&dns_options);
    strcpy(dns_options.lan_if, "br-test");
    dns_options.redirect_port = 5353u;
    dns_options.block_dot = true;
    CHECK(lt_nft_dns_redirect_build_command(LT_NFT_ACTION_INSTALL, &dns_options, command, sizeof(command)) == 0);
    CHECK(strstr(command, "add table inet adfilterd") != NULL);
    CHECK(strstr(command, "iifname \"br-test\" udp dport 53 redirect to :5353") != NULL);
    CHECK(strstr(command, "tcp dport 853 reject") != NULL);
    CHECK(lt_nft_dns_redirect_build_command(LT_NFT_ACTION_REMOVE, &dns_options, command, sizeof(command)) == 0);
    CHECK(strcmp(command, "delete table inet adfilterd\n") == 0);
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
