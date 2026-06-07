#ifndef LT_NFT_H
#define LT_NFT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_NFT_COMMAND_LEN 1024

typedef enum lt_nft_action {
    LT_NFT_ACTION_STATUS = 0,
    LT_NFT_ACTION_INSTALL = 1,
    LT_NFT_ACTION_REMOVE = 2
} lt_nft_action_t;

typedef struct lt_nft_audit_options {
    uint16_t group_base;
    uint32_t snaplen;
} lt_nft_audit_options_t;

typedef struct lt_nft_dns_redirect_options {
    char lan_if[64];
    uint16_t dns_port;
    uint16_t redirect_port;
    bool block_dot;
} lt_nft_dns_redirect_options_t;

LT_API void lt_nft_audit_options_defaults(lt_nft_audit_options_t *options);
LT_API int lt_nft_audit_build_command(lt_nft_action_t action,
                                      const lt_nft_audit_options_t *options,
                                      char *out, size_t out_size);
LT_API int lt_nft_audit_run(lt_nft_action_t action, const lt_nft_audit_options_t *options,
                            char *out, size_t out_size);
LT_API void lt_nft_dns_redirect_options_defaults(lt_nft_dns_redirect_options_t *options);
LT_API int lt_nft_dns_redirect_build_command(lt_nft_action_t action,
                                             const lt_nft_dns_redirect_options_t *options,
                                             char *out, size_t out_size);
LT_API int lt_nft_dns_redirect_run(lt_nft_action_t action,
                                   const lt_nft_dns_redirect_options_t *options,
                                   char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif
