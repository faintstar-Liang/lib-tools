#include <tools/nft.h>

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

void lt_nft_audit_options_defaults(lt_nft_audit_options_t *options)
{
    if (options != NULL) {
        options->group_base = 240u;
        options->snaplen = 192u;
    }
}

int lt_nft_audit_build_command(lt_nft_action_t action,
                               const lt_nft_audit_options_t *options,
                               char *out, size_t out_size)
{
    lt_nft_audit_options_t defaults;
    int n;

    if (out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    if (options == NULL) {
        lt_nft_audit_options_defaults(&defaults);
        options = &defaults;
    }
    if (options->group_base == 0u || options->snaplen == 0u) {
        return -EINVAL;
    }
    if (action == LT_NFT_ACTION_REMOVE) {
        n = snprintf(out, out_size, "delete table inet netaudit\n");
    } else if (action == LT_NFT_ACTION_STATUS) {
        n = snprintf(out, out_size, "list table inet netaudit\n");
    } else if (action == LT_NFT_ACTION_INSTALL) {
        unsigned input_pre = (unsigned)options->group_base;
        unsigned input_post = input_pre + 1u;
        unsigned forward_pre = input_pre + 2u;
        unsigned forward_post = input_pre + 3u;

        n = snprintf(out, out_size,
            "add table inet netaudit\n"
            "add chain inet netaudit input_pre { type filter hook input priority -301; policy accept; }\n"
            "add chain inet netaudit input_post { type filter hook input priority 301; policy accept; }\n"
            "add chain inet netaudit forward_pre { type filter hook forward priority -301; policy accept; }\n"
            "add chain inet netaudit forward_post { type filter hook forward priority 301; policy accept; }\n"
            "add rule inet netaudit input_pre log prefix \"netaudit:input:pre\" group %u snaplen %u comment \"netaudit managed\"\n"
            "add rule inet netaudit input_post log prefix \"netaudit:input:post\" group %u snaplen %u comment \"netaudit managed\"\n"
            "add rule inet netaudit forward_pre log prefix \"netaudit:forward:pre\" group %u snaplen %u comment \"netaudit managed\"\n"
            "add rule inet netaudit forward_post log prefix \"netaudit:forward:post\" group %u snaplen %u comment \"netaudit managed\"\n",
            input_pre, (unsigned)options->snaplen,
            input_post, (unsigned)options->snaplen,
            forward_pre, (unsigned)options->snaplen,
            forward_post, (unsigned)options->snaplen);
    } else {
        return -EINVAL;
    }
    if (n < 0 || (size_t)n >= out_size) {
        return -ENOSPC;
    }
    return 0;
}

static int lt_nft_write_all(int fd, const char *data, size_t len)
{
    size_t off = 0u;

    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (n == 0) {
            return -EPIPE;
        }
        off += (size_t)n;
    }
    return 0;
}

int lt_nft_audit_run(lt_nft_action_t action, const lt_nft_audit_options_t *options,
                     char *out, size_t out_size)
{
    char script[LT_NFT_COMMAND_LEN];
    int pipefd[2];
    posix_spawn_file_actions_t actions;
    pid_t pid;
    char *argv[] = { (char *)"nft", (char *)"-f", (char *)"-", NULL };
    int status;
    int rc;

    rc = lt_nft_audit_build_command(action, options, script, sizeof(script));
    if (rc != 0) {
        return rc;
    }
    if (out != NULL && out_size > 0u) {
        (void)snprintf(out, out_size, "%s", script);
    }
    if (pipe(pipefd) != 0) {
        return -errno;
    }
    rc = posix_spawn_file_actions_init(&actions);
    if (rc != 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -rc;
    }
    (void)posix_spawn_file_actions_adddup2(&actions, pipefd[0], STDIN_FILENO);
    (void)posix_spawn_file_actions_addclose(&actions, pipefd[0]);
    (void)posix_spawn_file_actions_addclose(&actions, pipefd[1]);
    rc = posix_spawnp(&pid, "nft", &actions, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipefd[0]);
    if (rc != 0) {
        close(pipefd[1]);
        return -rc;
    }
    rc = lt_nft_write_all(pipefd[1], script, strlen(script));
    close(pipefd[1]);
    if (rc != 0) {
        (void)waitpid(pid, &status, 0);
        return rc;
    }
    do {
        rc = waitpid(pid, &status, 0);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) {
        return -errno;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        return -EIO;
    }
    return 0;
}

void lt_nft_dns_redirect_options_defaults(lt_nft_dns_redirect_options_t *options)
{
    if (options != NULL) {
        memset(options, 0, sizeof(*options));
        (void)snprintf(options->lan_if, sizeof(options->lan_if), "%s", "br-lan");
        options->dns_port = 53u;
        options->redirect_port = 53u;
        options->block_dot = false;
    }
}

static int lt_nft_valid_iface(const char *iface)
{
    size_t i;

    if (iface == NULL || iface[0] == '\0' || strlen(iface) >= 64u) {
        return -EINVAL;
    }
    for (i = 0u; iface[i] != '\0'; i++) {
        unsigned char c = (unsigned char)iface[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) {
            return -EINVAL;
        }
    }
    return 0;
}

int lt_nft_dns_redirect_build_command(lt_nft_action_t action,
                                      const lt_nft_dns_redirect_options_t *options,
                                      char *out, size_t out_size)
{
    lt_nft_dns_redirect_options_t defaults;
    int n;

    if (out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    if (options == NULL) {
        lt_nft_dns_redirect_options_defaults(&defaults);
        options = &defaults;
    }
    if (lt_nft_valid_iface(options->lan_if) != 0 ||
        options->dns_port == 0u || options->redirect_port == 0u) {
        return -EINVAL;
    }
    if (action == LT_NFT_ACTION_REMOVE) {
        n = snprintf(out, out_size, "delete table inet adfilterd\n");
    } else if (action == LT_NFT_ACTION_STATUS) {
        n = snprintf(out, out_size, "list table inet adfilterd\n");
    } else if (action == LT_NFT_ACTION_INSTALL) {
        n = snprintf(out, out_size,
            "add table inet adfilterd\n"
            "add chain inet adfilterd prerouting { type nat hook prerouting priority dstnat; policy accept; }\n"
            "add rule inet adfilterd prerouting iifname \"%s\" udp dport %u redirect to :%u comment \"adfilterd managed dns udp\"\n"
            "add rule inet adfilterd prerouting iifname \"%s\" tcp dport %u redirect to :%u comment \"adfilterd managed dns tcp\"\n"
            "%s",
            options->lan_if, (unsigned)options->dns_port, (unsigned)options->redirect_port,
            options->lan_if, (unsigned)options->dns_port, (unsigned)options->redirect_port,
            options->block_dot ?
                "add chain inet adfilterd forward { type filter hook forward priority filter; policy accept; }\n"
                "add rule inet adfilterd forward tcp dport 853 reject comment \"adfilterd managed dot block\"\n" : "");
    } else {
        return -EINVAL;
    }
    if (n < 0 || (size_t)n >= out_size) {
        return -ENOSPC;
    }
    return 0;
}

int lt_nft_dns_redirect_run(lt_nft_action_t action,
                            const lt_nft_dns_redirect_options_t *options,
                            char *out, size_t out_size)
{
    char script[LT_NFT_COMMAND_LEN];
    int pipefd[2];
    posix_spawn_file_actions_t actions;
    pid_t pid;
    char *argv[] = { (char *)"nft", (char *)"-f", (char *)"-", NULL };
    int status;
    int rc;

    rc = lt_nft_dns_redirect_build_command(action, options, script, sizeof(script));
    if (rc != 0) {
        return rc;
    }
    if (out != NULL && out_size > 0u) {
        (void)snprintf(out, out_size, "%s", script);
    }
    if (pipe(pipefd) != 0) {
        return -errno;
    }
    rc = posix_spawn_file_actions_init(&actions);
    if (rc != 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -rc;
    }
    (void)posix_spawn_file_actions_adddup2(&actions, pipefd[0], STDIN_FILENO);
    (void)posix_spawn_file_actions_addclose(&actions, pipefd[0]);
    (void)posix_spawn_file_actions_addclose(&actions, pipefd[1]);
    rc = posix_spawnp(&pid, "nft", &actions, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipefd[0]);
    if (rc != 0) {
        close(pipefd[1]);
        return -rc;
    }
    rc = lt_nft_write_all(pipefd[1], script, strlen(script));
    close(pipefd[1]);
    if (rc != 0) {
        (void)waitpid(pid, &status, 0);
        return rc;
    }
    do {
        rc = waitpid(pid, &status, 0);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) {
        return -errno;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        return -EIO;
    }
    return 0;
}
